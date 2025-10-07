#pragma once

#include <memory>
#include <vector>
#include <functional>
#include "Result.h"

namespace globe {

struct TileCoord {
    int z, x, y;
    
    bool operator==(const TileCoord& other) const {
        return z == other.z && x == other.x && y == other.y;
    }
    
    bool operator<(const TileCoord& other) const {
        if (z != other.z) return z < other.z;
        if (x != other.x) return x < other.x;
        return y < other.y;
    }
};

struct TileData {
    std::vector<unsigned char> imageData;
    int width = 0;
    int height = 0;
    int channels = 0;
    
    bool isValid() const {
        return !imageData.empty() && width > 0 && height > 0 && channels > 0;
    }
    
    size_t sizeInBytes() const {
        return imageData.size();
    }
};

// Callback for async tile loading
using TileCallback = std::function<void(const TileCoord&, Result<TileData>)>;

// Abstract tile provider interface
class ITileProvider {
public:
    virtual ~ITileProvider() = default;
    
    // Synchronous loading
    virtual Result<TileData> loadTile(const TileCoord& coord) = 0;
    
    // Asynchronous loading
    virtual void loadTileAsync(const TileCoord& coord, TileCallback callback) = 0;
    
    // Check if tile exists without loading
    virtual bool tileExists(const TileCoord& coord) const = 0;
    
    // Cancel pending requests
    virtual void cancelAll() = 0;
};

// Abstract cache interface
class ITileCache {
public:
    virtual ~ITileCache() = default;
    
    virtual Result<TileData> get(const TileCoord& coord) = 0;
    virtual Result<void> put(const TileCoord& coord, const TileData& data) = 0;
    virtual bool contains(const TileCoord& coord) const = 0;
    virtual void remove(const TileCoord& coord) = 0;
    virtual void clear() = 0;
    virtual size_t size() const = 0;
    virtual size_t sizeInBytes() const = 0;
};

} // namespace globe

// Hash specialization for TileCoord
namespace std {
    template<>
    struct hash<globe::TileCoord> {
        size_t operator()(const globe::TileCoord& t) const {
            return ((hash<int>()(t.z) ^ (hash<int>()(t.x) << 1)) >> 1) ^ (hash<int>()(t.y) << 1);
        }
    };
}