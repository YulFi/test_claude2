#pragma once

#include "ITileProvider.h"
#include "ILogger.h"
#include <stb_image.h>
#include <string>
#include <memory>
#include <thread>
#include <mutex>
#include <atomic>
#include <condition_variable>
#include <queue>
#include <filesystem>

namespace globe
{

// Request for async loading queue
struct LocalLoadRequest
{
    TileCoord coord;
    TileCallback callback;
};

// Statistics for local tile loading
struct LocalTileStats
{
    std::atomic<uint64_t> totalLoads{ 0 };
    std::atomic<uint64_t> successfulLoads{ 0 };
    std::atomic<uint64_t> failedLoads{ 0 };
    std::atomic<uint64_t> totalBytesLoaded{ 0 };
    std::atomic<uint64_t> totalLoadTimeMs{ 0 };

    void reset() {
        totalLoads = 0;
        successfulLoads = 0;
        failedLoads = 0;
        totalBytesLoaded = 0;
        totalLoadTimeMs = 0;
    }

    float getSuccessRate() const {
        uint64_t total = totalLoads.load();
        return total > 0 ? (100.0f * successfulLoads.load() / total) : 0.0f;
    }

    float getAverageLoadTimeMs() const {
        uint64_t total = totalLoads.load();
        return total > 0 ? (float)totalLoadTimeMs.load() / total : 0.0f;
    }
};

/**
 * LocalTileProvider - Loads tiles from local disk storage
 *
 * Folder structure: {baseDirectory}/{z}/{x}/{y}.png
 * Example: ./tiles/5/12/8.png for tile at zoom 5, x=12, y=8
 *
 * Features:
 * - Synchronous and asynchronous loading
 * - Thread-safe operation
 * - Statistics tracking
 * - Supports multiple image formats (PNG, JPG, etc.)
 * - Safe shutdown with graceful cleanup
 */
class LocalTileProvider : public ITileProvider
{
private:
    std::string baseDirectory_;
    std::shared_ptr<ILogger> logger_;

    // Worker thread for async operations
    std::thread workerThread_;
    std::atomic<bool> running_{ true };

    // Request queue
    std::queue<LocalLoadRequest> requestQueue_;
    mutable std::mutex queueMutex_;
    std::condition_variable queueCV_;

    // Statistics
    LocalTileStats stats_;

    /**
     * Build file path from tile coordinates
     * Format: {baseDirectory}/{z}/{x}/{y}.png
     */
    std::string buildFilePath(const TileCoord& coord) const {
        namespace fs = std::filesystem;

        fs::path path = fs::path(baseDirectory_) /
                       std::to_string(coord.z) /
                       std::to_string(coord.x) /
                       (std::to_string(coord.y) + ".png");

        return path.string();
    }

    /**
     * Load tile data from file
     * Returns Result<TileData> with error information on failure
     */
    Result<TileData> loadFromFile(const TileCoord& coord) {
        namespace fs = std::filesystem;

        std::string filePath = buildFilePath(coord);

        // Check if file exists
        if (!fs::exists(filePath)) {
            return Error(ErrorCode::ResourceNotFound,
                        "Tile file not found",
                        filePath);
        }

        // Check if it's a regular file
        if (!fs::is_regular_file(filePath)) {
            return Error(ErrorCode::DiskIOError,
                        "Path is not a regular file",
                        filePath);
        }

        auto startTime = std::chrono::steady_clock::now();

        // Load image using stb_image
        stbi_set_flip_vertically_on_load(true);
        int width, height, channels;

        unsigned char* imgData = stbi_load(
            filePath.c_str(),
            &width, &height, &channels, 0
        );

        auto endTime = std::chrono::steady_clock::now();
        auto durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            endTime - startTime
        ).count();

        stats_.totalLoads++;
        stats_.totalLoadTimeMs += durationMs;

        if (!imgData) {
            stats_.failedLoads++;
            return Error(ErrorCode::ImageDecodeError,
                        "Failed to decode image: " + std::string(stbi_failure_reason()),
                        filePath);
        }

        // Create TileData
        TileData tile;
        tile.width = width;
        tile.height = height;
        tile.channels = channels;
        tile.imageData.assign(imgData, imgData + width * height * channels);

        stbi_image_free(imgData);

        stats_.successfulLoads++;
        stats_.totalBytesLoaded += tile.sizeInBytes();

        if (logger_) {
            logger_->debug("Loaded local tile z=" + std::to_string(coord.z) +
                          " x=" + std::to_string(coord.x) +
                          " y=" + std::to_string(coord.y) +
                          " (" + std::to_string(durationMs) + "ms, " +
                          std::to_string(tile.sizeInBytes() / 1024) + "KB) from " + filePath);
        }

        return tile;
    }

    /**
     * Worker thread function for async loading
     */
    void workerThreadFunc() {
        while (running_) {
            LocalLoadRequest request;
            bool hasWork = false;

            // Wait for work
            {
                std::unique_lock<std::mutex> lock(queueMutex_);
                queueCV_.wait(lock, [this] {
                    return !requestQueue_.empty() || !running_;
                });

                if (!running_) break;

                if (!requestQueue_.empty()) {
                    request = std::move(requestQueue_.front());
                    requestQueue_.pop();
                    hasWork = true;
                }
            }

            // Process request
            if (hasWork && running_) {
                Result<TileData> result = loadFromFile(request.coord);

                // Invoke callback
                if (request.callback && running_) {
                    request.callback(request.coord, std::move(result));
                }
            }
        }
    }

public:
    /**
     * Constructor
     * @param baseDirectory Base directory where tiles are stored (e.g., "./tiles")
     * @param logger Optional logger for diagnostics
     */
    explicit LocalTileProvider(
        const std::string& baseDirectory,
        std::shared_ptr<ILogger> logger = nullptr
    )
        : baseDirectory_(baseDirectory)
        , logger_(std::move(logger))
    {
        namespace fs = std::filesystem;

        // Normalize path (remove trailing slashes, etc.)
        baseDirectory_ = fs::path(baseDirectory).string();

        if (logger_) {
            logger_->info("LocalTileProvider initialized");
            logger_->info("  Base directory: " + baseDirectory_);

            if (fs::exists(baseDirectory_)) {
                logger_->info("  Directory exists: YES");
            } else {
                logger_->warning("  Directory exists: NO (will return errors until created)");
            }
        }

        // Start worker thread
        workerThread_ = std::thread(&LocalTileProvider::workerThreadFunc, this);
    }

    ~LocalTileProvider() override {
        // Stop worker thread
        running_ = false;
        queueCV_.notify_all();

        if (workerThread_.joinable()) {
            workerThread_.join();
        }

        if (logger_) {
            logger_->info("LocalTileProvider statistics:");
            logger_->info("  Total loads: " + std::to_string(stats_.totalLoads.load()));
            logger_->info("  Successful: " + std::to_string(stats_.successfulLoads.load()));
            logger_->info("  Failed: " + std::to_string(stats_.failedLoads.load()));
            logger_->info("  Success rate: " + std::to_string(stats_.getSuccessRate()) + "%");
            logger_->info("  Average load time: " + std::to_string(stats_.getAverageLoadTimeMs()) + "ms");
            logger_->info("  Total data: " + std::to_string(stats_.totalBytesLoaded.load() / 1024 / 1024) + " MB");
        }
    }

    // ITileProvider interface implementation

    /**
     * Synchronously load a tile from disk
     */
    Result<TileData> loadTile(const TileCoord& coord) override {
        return loadFromFile(coord);
    }

    /**
     * Asynchronously load a tile from disk
     * Callback will be invoked from worker thread when complete
     */
    void loadTileAsync(const TileCoord& coord, TileCallback callback) override {
        if (!running_) return;

        std::lock_guard<std::mutex> lock(queueMutex_);
        requestQueue_.push({ coord, std::move(callback) });
        queueCV_.notify_one();
    }

    /**
     * Check if a tile exists on disk without loading it
     */
    bool tileExists(const TileCoord& coord) const override {
        namespace fs = std::filesystem;
        std::string filePath = buildFilePath(coord);
        return fs::exists(filePath) && fs::is_regular_file(filePath);
    }

    /**
     * Cancel all pending async requests
     */
    void cancelAll() override {
        std::lock_guard<std::mutex> lock(queueMutex_);
        std::queue<LocalLoadRequest> empty;
        std::swap(requestQueue_, empty);

        if (logger_) {
            logger_->info("Cancelled all pending local tile loads");
        }
    }

    // Additional utility methods

    /**
     * Get the base directory path
     */
    const std::string& getBaseDirectory() const {
        return baseDirectory_;
    }

    /**
     * Get number of pending async requests
     */
    int getPendingCount() const {
        std::lock_guard<std::mutex> lock(queueMutex_);
        return static_cast<int>(requestQueue_.size());
    }

    /**
     * Get statistics
     */
    const LocalTileStats& getStats() const {
        return stats_;
    }

    /**
     * Reset statistics
     */
    void resetStats() {
        stats_.reset();
    }

    /**
     * Check if base directory exists
     */
    bool baseDirectoryExists() const {
        namespace fs = std::filesystem;
        return fs::exists(baseDirectory_) && fs::is_directory(baseDirectory_);
    }

    /**
     * Create base directory if it doesn't exist
     * Returns true on success
     */
    bool createBaseDirectory() {
        namespace fs = std::filesystem;
        try {
            if (fs::create_directories(baseDirectory_)) {
                if (logger_) {
                    logger_->info("Created base directory: " + baseDirectory_);
                }
                return true;
            }
            return true; // Already exists
        } catch (const fs::filesystem_error& e) {
            if (logger_) {
                logger_->error("Failed to create base directory: " + std::string(e.what()));
            }
            return false;
        }
    }

    /**
     * Scan directory and count available tiles
     * Warning: Can be slow for large tile sets
     */
    size_t countAvailableTiles() const {
        namespace fs = std::filesystem;

        if (!baseDirectoryExists()) return 0;

        size_t count = 0;
        try {
            for (const auto& entry : fs::recursive_directory_iterator(baseDirectory_)) {
                if (entry.is_regular_file() && entry.path().extension() == ".png") {
                    count++;
                }
            }
        } catch (const fs::filesystem_error& e) {
            if (logger_) {
                logger_->error("Error scanning directory: " + std::string(e.what()));
            }
        }

        return count;
    }
};

} // namespace globe
