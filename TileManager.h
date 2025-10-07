#pragma once

#include "ITileProvider.h"
#include "ILogger.h"
#include <memory>
#include <atomic>
#include <unordered_map>
#include <mutex>

namespace globe
{

enum class CacheLayer
{
    Memory,
    Disk,
    Network
};

struct TileStats
{
    int memoryHits = 0;
    int diskHits = 0;
    int networkLoads = 0;
    int failures = 0;

    int totalRequests() const {
        return memoryHits + diskHits + networkLoads + failures;
    }

    float memoryHitRate() const {
        int total = totalRequests();
        return total > 0 ? (100.0f * memoryHits / total) : 0.0f;
    }

    float cacheHitRate() const {
        int total = totalRequests();
        int hits = memoryHits + diskHits;
        return total > 0 ? (100.0f * hits / total) : 0.0f;
    }
};

class TileManager
{
private:
    std::shared_ptr<ITileProvider> networkProvider_;
    std::shared_ptr<ITileCache> memoryCache_;
    std::shared_ptr<ITileCache> diskCache_;
    std::shared_ptr<ILogger> logger_;

    // Statistics
    std::atomic<int> memoryHits_{ 0 };
    std::atomic<int> diskHits_{ 0 };
    std::atomic<int> networkLoads_{ 0 };
    std::atomic<int> failures_{ 0 };

    // Track pending async requests to avoid duplicates
    std::unordered_map<TileCoord, std::vector<TileCallback>> pendingRequests_;
    mutable std::mutex pendingMutex_;  // mutable so it can be locked in const methods
    
    std::atomic<bool> isShuttingDown_{false};

    void recordHit(CacheLayer layer) {
        switch (layer)
        {
            case CacheLayer::Memory:
                memoryHits_++;
                break;
            case CacheLayer::Disk:
                diskHits_++;
                break;
            case CacheLayer::Network:
                networkLoads_++;
                break;
        }
    }

    void recordFailure() {
        failures_++;
    }

public:
    TileManager(
        std::shared_ptr<ITileProvider> networkProvider,
        std::shared_ptr<ITileCache> memoryCache,
        std::shared_ptr<ITileCache> diskCache,
        std::shared_ptr<ILogger> logger = nullptr
    )
        : networkProvider_(std::move(networkProvider))
        , memoryCache_(std::move(memoryCache))
        , diskCache_(std::move(diskCache))
        , logger_(std::move(logger))
    {
        if (logger_ && !isShuttingDown_)
        {
            logger_->info("TileManager initialized with multi-level caching");
        }
    }

    ~TileManager() {
        isShuttingDown_ = true;
    }

    // Synchronous loading with cache hierarchy
    Result<TileData> getTile(const TileCoord& coord) {
        if (isShuttingDown_) {
            return Error(ErrorCode::ResourceNotFound, "TileManager is shutting down");
        }
        
        // Level 1: Memory cache
        if (memoryCache_)
        {
            auto result = memoryCache_->get(coord);
            if (result.isOk())
            {
                recordHit(CacheLayer::Memory);
                if (logger_ && !isShuttingDown_)
                {
                    logger_->debug("Memory cache hit for tile z=" +
                                   std::to_string(coord.z) + " x=" +
                                   std::to_string(coord.x) + " y=" +
                                   std::to_string(coord.y));
                }
                return result;
            }
        }

        // Level 2: Disk cache
        if (diskCache_)
        {
            auto result = diskCache_->get(coord);
            if (result.isOk())
            {
                recordHit(CacheLayer::Disk);

                // Promote to memory cache
                if (memoryCache_)
                {
                    memoryCache_->put(coord, result.value());
                }

                if (logger_ && !isShuttingDown_)
                {
                    logger_->debug("Disk cache hit for tile z=" +
                                   std::to_string(coord.z) + " x=" +
                                   std::to_string(coord.x) + " y=" +
                                   std::to_string(coord.y));
                }

                return result;
            }
        }

        // Level 3: Network
        if (logger_ && !isShuttingDown_)
        {
            logger_->debug("Cache miss, loading from network: z=" +
                           std::to_string(coord.z) + " x=" +
                           std::to_string(coord.x) + " y=" +
                           std::to_string(coord.y));
        }

        auto result = networkProvider_->loadTile(coord);

        if (result.isOk())
        {
            recordHit(CacheLayer::Network);

            const TileData& tile = result.value();

            // Store in both caches
            if (diskCache_)
            {
                auto cacheResult = diskCache_->put(coord, tile);
                if (cacheResult.isError() && logger_ && !isShuttingDown_)
                {
                    logger_->warning("Failed to cache tile to disk: " +
                                     cacheResult.error().message);
                }
            }

            if (memoryCache_)
            {
                auto cacheResult = memoryCache_->put(coord, tile);
                if (cacheResult.isError() && logger_ && !isShuttingDown_)
                {
                    logger_->warning("Failed to cache tile to memory: " +
                                     cacheResult.error().message);
                }
            }
        }
        else
        {
            recordFailure();
            if (logger_ && !isShuttingDown_)
            {
                logger_->error("Failed to load tile: " + result.error().message);
            }
        }

        return result;
    }

    // Asynchronous loading
    void getTileAsync(const TileCoord& coord, TileCallback callback) {
        if (isShuttingDown_) {
            return;
        }
        
        // Check if already pending
        {
            std::lock_guard<std::mutex> lock(pendingMutex_);
            auto it = pendingRequests_.find(coord);
            if (it != pendingRequests_.end())
            {
                // Add callback to existing request
                it->second.push_back(std::move(callback));
                if (logger_ && !isShuttingDown_)
                {
                    logger_->debug("Joined existing request for tile z=" +
                                   std::to_string(coord.z));
                }
                return;
            }
            // Mark as pending
            pendingRequests_[coord].push_back(std::move(callback));
        }

        // Try synchronous caches first
        if (memoryCache_ && memoryCache_->contains(coord))
        {
            auto result = memoryCache_->get(coord);
            recordHit(CacheLayer::Memory);
            notifyCallbacks(coord, std::move(result));
            return;
        }

        if (diskCache_ && diskCache_->contains(coord))
        {
            auto result = diskCache_->get(coord);
            if (result.isOk())
            {
                recordHit(CacheLayer::Disk);
                if (memoryCache_)
                {
                    memoryCache_->put(coord, result.value());
                }
                notifyCallbacks(coord, std::move(result));
                return;
            }
        }

        // Load from network asynchronously
        networkProvider_->loadTileAsync(coord,
                                        [this, coord](const TileCoord& c, Result<TileData> result) {
            if (isShuttingDown_) return;
            
            if (result.isOk())
            {
                recordHit(CacheLayer::Network);

                const TileData& tile = result.value();

                // Cache it
                if (diskCache_)
                {
                    diskCache_->put(c, tile);
                }
                if (memoryCache_)
                {
                    memoryCache_->put(c, tile);
                }
            }
            else
            {
                recordFailure();
            }

            notifyCallbacks(c, std::move(result));
        });
    }

    // Prefetch tiles (no callback, just populate cache)
    void prefetch(const std::vector<TileCoord>& coords) {
        if (isShuttingDown_) return;
        
        for (const auto& coord : coords)
        {
            getTileAsync(coord, nullptr);
        }
    }

    // Cache management
    void clearMemoryCache() {
        if (isShuttingDown_) return;
        
        if (memoryCache_)
        {
            memoryCache_->clear();
            if (logger_ && !isShuttingDown_)
            {
                logger_->info("Memory cache cleared");
            }
        }
    }

    void clearDiskCache() {
        if (isShuttingDown_) return;
        
        if (diskCache_)
        {
            diskCache_->clear();
            if (logger_ && !isShuttingDown_)
            {
                logger_->info("Disk cache cleared");
            }
        }
    }

    void clearAllCaches() {
        clearMemoryCache();
        clearDiskCache();
    }

    // Statistics
    TileStats getStats() const {
        TileStats stats;
        stats.memoryHits = memoryHits_.load();
        stats.diskHits = diskHits_.load();
        stats.networkLoads = networkLoads_.load();
        stats.failures = failures_.load();
        return stats;
    }

    void resetStats() {
        memoryHits_ = 0;
        diskHits_ = 0;
        networkLoads_ = 0;
        failures_ = 0;
    }

    void printStats() const {
        if (isShuttingDown_) return;
        
        TileStats stats = getStats();

        if (logger_)
        {
            logger_->info("Tile Statistics:");
            logger_->info("  Memory hits: " + std::to_string(stats.memoryHits));
            logger_->info("  Disk hits: " + std::to_string(stats.diskHits));
            logger_->info("  Network loads: " + std::to_string(stats.networkLoads));
            logger_->info("  Failures: " + std::to_string(stats.failures));
            logger_->info("  Total requests: " + std::to_string(stats.totalRequests()));
            logger_->info("  Memory hit rate: " +
                          std::to_string(stats.memoryHitRate()) + "%");
            logger_->info("  Cache hit rate: " +
                          std::to_string(stats.cacheHitRate()) + "%");
        }
    }

    size_t getMemoryCacheSize() const {
        return memoryCache_ ? memoryCache_->size() : 0;
    }

    size_t getDiskCacheSize() const {
        return diskCache_ ? diskCache_->size() : 0;
    }

private:
    void notifyCallbacks(const TileCoord& coord, Result<TileData> result) {
        if (isShuttingDown_) return;
        
        std::vector<TileCallback> callbacks;
        {
            std::lock_guard<std::mutex> lock(pendingMutex_);
            auto it = pendingRequests_.find(coord);
            if (it != pendingRequests_.end())
            {
                callbacks = std::move(it->second);
                pendingRequests_.erase(it);
            }
        }

        for (auto& callback : callbacks)
        {
            if (callback && !isShuttingDown_)
            {
                callback(coord, result);
            }
        }
    }
};

} // namespace globe
