#pragma once

#include "ITileProvider.h"
#include "ILogger.h"
#include <unordered_map>
#include <list>
#include <mutex>
#include <memory>
#include <atomic>

namespace globe
{

// Thread-safe LRU cache
class MemoryCache : public ITileCache
{
private:
    struct CacheEntry
    {
        TileCoord coord;
        TileData data;
        size_t size;
    };

    using CacheList = std::list<CacheEntry>;
    using CacheMap = std::unordered_map<TileCoord, CacheList::iterator>;

    CacheList entries_;
    CacheMap map_;
    size_t maxSizeBytes_;
    size_t currentSizeBytes_ = 0;
    mutable std::mutex mutex_;  // mutable so it can be locked in const methods
    std::shared_ptr<ILogger> logger_;
    std::atomic<bool> isShuttingDown_{false};

    void evictLRU() {
        while (currentSizeBytes_ > maxSizeBytes_ && !entries_.empty())
        {
            auto& oldest = entries_.back();
            currentSizeBytes_ -= oldest.size;
            map_.erase(oldest.coord);
            entries_.pop_back();

            if (logger_ && !isShuttingDown_)
            {
                logger_->debug("Evicted tile from memory cache: z=" +
                               std::to_string(oldest.coord.z) + " x=" +
                               std::to_string(oldest.coord.x) + " y=" +
                               std::to_string(oldest.coord.y));
            }
        }
    }

    void moveToFront(CacheList::iterator it) {
        entries_.splice(entries_.begin(), entries_, it);
    }

public:
    MemoryCache(size_t maxSizeBytes, std::shared_ptr<ILogger> logger = nullptr)
        : maxSizeBytes_(maxSizeBytes), logger_(std::move(logger)) {
    }

    ~MemoryCache() {
        isShuttingDown_ = true;
    }

    Result<TileData> get(const TileCoord& coord) override {
        if (isShuttingDown_) {
            return Error(ErrorCode::ResourceNotFound, "Cache is shutting down");
        }
        
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = map_.find(coord);
        if (it == map_.end())
        {
            return Error(ErrorCode::ResourceNotFound, "Tile not in cache");
        }

        moveToFront(it->second);
        return it->second->data;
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

        // Remove if already exists
        auto it = map_.find(coord);
        if (it != map_.end())
        {
            currentSizeBytes_ -= it->second->size;
            entries_.erase(it->second);
            map_.erase(it);
        }

        // Add new entry
        size_t dataSize = data.sizeInBytes();
        entries_.push_front({ coord, data, dataSize });
        map_[coord] = entries_.begin();
        currentSizeBytes_ += dataSize;

        // Evict if necessary
        evictLRU();

        if (logger_ && !isShuttingDown_)
        {
            logger_->debug("Added tile to memory cache: z=" + std::to_string(coord.z) +
                           " x=" + std::to_string(coord.x) + " y=" + std::to_string(coord.y) +
                           " (" + std::to_string(dataSize / 1024) + " KB)");
        }

        return Result<void>();
    }

    bool contains(const TileCoord& coord) const override {
        if (isShuttingDown_) {
            return false;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);
        return map_.find(coord) != map_.end();
    }

    void remove(const TileCoord& coord) override {
        if (isShuttingDown_) {
            return;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = map_.find(coord);
        if (it != map_.end())
        {
            currentSizeBytes_ -= it->second->size;
            entries_.erase(it->second);
            map_.erase(it);
        }
    }

    void clear() override {
        if (isShuttingDown_) {
            return;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
        map_.clear();
        currentSizeBytes_ = 0;

        if (logger_ && !isShuttingDown_)
        {
            logger_->info("Memory cache cleared");
        }
    }

    size_t size() const override {
        if (isShuttingDown_) {
            return 0;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);
        return map_.size();
    }

    size_t sizeInBytes() const override {
        if (isShuttingDown_) {
            return 0;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);
        return currentSizeBytes_;
    }

    void setMaxSize(size_t maxSizeBytes) {
        if (isShuttingDown_) {
            return;
        }
        
        std::lock_guard<std::mutex> lock(mutex_);
        maxSizeBytes_ = maxSizeBytes;
        evictLRU();
    }
};

} // namespace globe
