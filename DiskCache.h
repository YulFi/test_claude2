#pragma once

#include "ITileProvider.h"
#include "ILogger.h"
#include "Result.h"
#include <stb_image.h>
#include <stb_image_write.h>
#include <filesystem>
#include <mutex>
#include <memory>
#include <atomic>
#include <thread>
#include <chrono>

namespace fs = std::filesystem;

namespace globe
{

class DiskCache : public ITileCache
{
private:
    fs::path cacheDir_;
    size_t maxSizeBytes_;
    mutable std::mutex mutex_;  // mutable so it can be locked in const methods
    std::shared_ptr<ILogger> logger_;
    std::atomic<bool> isShuttingDown_{false};

    fs::path getTilePath(const TileCoord& coord) const {
        return cacheDir_ / std::to_string(coord.z) /
            std::to_string(coord.x) /
            (std::to_string(coord.y) + ".png");
    }

    Result<void> ensureDirectoryExists(const fs::path& path) const {
        try
        {
            if (!fs::exists(path))
            {
                fs::create_directories(path);
            }
            return Result<void>();
        }
        catch (const fs::filesystem_error& e)
        {
            return Error(ErrorCode::DiskIOError,
                         "Failed to create directory: " + std::string(e.what()),
                         path.string());
        }
    }

    size_t calculateCacheSize() const {
        size_t totalSize = 0;
        try
        {
            for (const auto& entry : fs::recursive_directory_iterator(cacheDir_))
            {
                if (entry.is_regular_file())
                {
                    totalSize += entry.file_size();
                }
            }
        }
        catch (const fs::filesystem_error& e)
        {
            if (logger_ && !isShuttingDown_)
            {
                logger_->warning("Error calculating cache size: " + std::string(e.what()));
            }
        }
        return totalSize;
    }

    void evictOldestIfNecessary() {
        size_t currentSize = calculateCacheSize();
        if (currentSize <= maxSizeBytes_) return;

        // Collect all files with their last write time
        struct FileInfo
        {
            fs::path path;
            fs::file_time_type lastWrite;
            size_t size;
        };

        std::vector<FileInfo> files;
        try
        {
            for (const auto& entry : fs::recursive_directory_iterator(cacheDir_))
            {
                if (entry.is_regular_file() && entry.path().extension() == ".png")
                {
                    files.push_back({
                        entry.path(),
                        fs::last_write_time(entry.path()),
                        entry.file_size()
                                    });
                }
            }
        }
        catch (const fs::filesystem_error&)
        {
            return;
        }

        // Sort by last write time (oldest first)
        std::sort(files.begin(), files.end(),
                  [](const FileInfo& a, const FileInfo& b) {
            return a.lastWrite < b.lastWrite;
        });

        // Delete oldest files until under limit
        for (const auto& file : files)
        {
            if (currentSize <= maxSizeBytes_) break;

            try
            {
                fs::remove(file.path);
                currentSize -= file.size;

                if (logger_ && !isShuttingDown_)
                {
                    logger_->debug("Evicted tile from disk cache: " + file.path.string());
                }
            }
            catch (const fs::filesystem_error&)
            {
                // Continue even if deletion fails
            }
        }
    }

public:
    DiskCache(const std::string& cachePath, size_t maxSizeBytes,
              std::shared_ptr<ILogger> logger = nullptr)
        : cacheDir_(cachePath)
        , maxSizeBytes_(maxSizeBytes)
        , logger_(std::move(logger))
    {
        auto result = ensureDirectoryExists(cacheDir_);
        if (result.isError() && logger_ && !isShuttingDown_)
        {
            logger_->error("Failed to initialize disk cache: " + result.error().message);
        }
        else if (logger_ && !isShuttingDown_)
        {
            size_t cacheSize = calculateCacheSize();
            int tileCount = static_cast<int>(size());
            logger_->info("Disk cache initialized at " + cacheDir_.string() +
                          " (" + std::to_string(tileCount) + " tiles, " +
                          std::to_string(cacheSize / 1024 / 1024) + " MB)");
        }
    }

    ~DiskCache() {
        isShuttingDown_ = true;

        // Give ongoing operations a moment to check the flag and exit
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // Try to acquire the lock to ensure no operations are in progress
        // Use try_lock with timeout to avoid deadlock
        std::unique_lock<std::mutex> lock(mutex_, std::defer_lock);
        for (int i = 0; i < 10 && !lock.try_lock(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        // Lock will be released automatically when destructor completes
    }

    Result<TileData> get(const TileCoord& coord) override {
        if (isShuttingDown_) {
            return Error(ErrorCode::ResourceNotFound, "Cache is shutting down");
        }
        
        std::lock_guard<std::mutex> lock(mutex_);

        fs::path tilePath = getTilePath(coord);

        if (!fs::exists(tilePath))
        {
            return Error(ErrorCode::ResourceNotFound, "Tile not found in disk cache");
        }

        // Load image using stb_image
        stbi_set_flip_vertically_on_load(false);

        int width, height, channels;
        unsigned char* imgData = stbi_load(tilePath.string().c_str(),
                                           &width, &height, &channels, 0);

        if (!imgData)
        {
            return Error(ErrorCode::ImageDecodeError,
                         "Failed to load image from disk",
                         tilePath.string());
        }

        TileData tile;
        tile.width = width;
        tile.height = height;
        tile.channels = channels;
        tile.imageData.assign(imgData, imgData + width * height * channels);

        stbi_image_free(imgData);

        // Update access time
        try
        {
            fs::last_write_time(tilePath, fs::file_time_type::clock::now());
        }
        catch (...)
        {
            // Ignore errors updating access time
        }

        return tile;
    }

    Result<void> put(const TileCoord& coord, const TileData& data) override {
        if (isShuttingDown_) {
            return Error(ErrorCode::DiskIOError, "Cache is shutting down");
        }
        
        if (!data.isValid())
        {
            return Error(ErrorCode::InvalidParameter, "Invalid tile data");
        }

        std::lock_guard<std::mutex> lock(mutex_);

        fs::path tilePath = getTilePath(coord);

        auto dirResult = ensureDirectoryExists(tilePath.parent_path());
        if (dirResult.isError())
        {
            return dirResult;
        }

        // Write using stb_image_write
        int success = stbi_write_png(
            tilePath.string().c_str(),
            data.width,
            data.height,
            data.channels,
            data.imageData.data(),
            data.width * data.channels
        );

        if (!success)
        {
            return Error(ErrorCode::DiskIOError,
                         "Failed to write tile to disk",
                         tilePath.string());
        }

        // Evict old tiles if necessary
        evictOldestIfNecessary();

        if (logger_ && !isShuttingDown_)
        {
            logger_->debug("Saved tile to disk cache: z=" + std::to_string(coord.z) +
                           " x=" + std::to_string(coord.x) + " y=" + std::to_string(coord.y));
        }

        return Result<void>();
    }

    bool contains(const TileCoord& coord) const override {
        if (isShuttingDown_) {
            return false;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);
        return fs::exists(getTilePath(coord));
    }

    void remove(const TileCoord& coord) override {
        if (isShuttingDown_) {
            return;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);

        fs::path tilePath = getTilePath(coord);
        try
        {
            if (fs::exists(tilePath))
            {
                fs::remove(tilePath);
            }
        }
        catch (const fs::filesystem_error& e)
        {
            if (logger_ && !isShuttingDown_)
            {
                logger_->warning("Failed to remove tile: " + std::string(e.what()));
            }
        }
    }

    void clear() override {
        if (isShuttingDown_) {
            return;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);

        try
        {
            if (fs::exists(cacheDir_))
            {
                fs::remove_all(cacheDir_);
                fs::create_directories(cacheDir_);

                if (logger_ && !isShuttingDown_)
                {
                    logger_->info("Disk cache cleared");
                }
            }
        }
        catch (const fs::filesystem_error& e)
        {
            if (logger_ && !isShuttingDown_)
            {
                logger_->error("Failed to clear cache: " + std::string(e.what()));
            }
        }
    }

    size_t size() const override {
        if (isShuttingDown_) {
            return 0;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);

        size_t count = 0;
        try
        {
            for (const auto& entry : fs::recursive_directory_iterator(cacheDir_))
            {
                if (entry.is_regular_file() && entry.path().extension() == ".png")
                {
                    count++;
                }
            }
        }
        catch (const fs::filesystem_error&)
        {
            // Return 0 on error
        }
        return count;
    }

    size_t sizeInBytes() const override {
        if (isShuttingDown_) {
            return 0;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);
        return calculateCacheSize();
    }
};

} // namespace globe
