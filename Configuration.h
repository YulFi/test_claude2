#pragma once

#include <string>
#include <cstdint>
#include "WMTSCapabilities.h"
#include "ILogger.h"
#include <memory>

namespace globe {

struct RenderConfig {
    int windowWidth = 1920;
    int windowHeight = 1080;
    int msaaSamples = 4;
    float fieldOfView = 45.0f;
    float nearPlane = 10.0f;
    float farPlane = 100000.0f;
    bool enableVSync = true;
    bool enableFrustumCulling = true;
};

struct TileConfig {
    std::string serverUrl = "https://tile.openstreetmap.org/{z}/{x}/{y}.png";
    std::string capabilitiesUrl = "https://osmlab.github.io/wmts-osm/WMTSCapabilities.xml";
    std::string userAgent = "WMTS-Globe-Renderer/2.0";
    int tileSize = 256;
    int minZoomLevel = 1;
    int maxZoomLevel = 9;
    int tilesPerFrame = 10;
    int downloadThreads = 8;
    int downloadTimeoutSeconds = 10;
};

struct CacheConfig {
    std::string directory = "./tile_cache";
    size_t maxMemoryCacheSizeMB = 512;
    size_t maxDiskCacheSizeMB = 2048;
    bool enableDiskCache = true;
    bool enableMemoryCache = true;
};

struct MeshConfig {
    int subdivisions = 64;
    double earthRadiusKm = 6371.0;
};

struct CameraConfig {
    float initialDistance = 15000.0f;
    float minDistance = 500.0f;
    float maxDistance = 50000.0f;
    float zoomSpeed = 1.0f;
    float rotationSensitivity = 1.0f;
};

class Configuration {
private:
    RenderConfig render_;
    TileConfig tile_;
    CacheConfig cache_;
    MeshConfig mesh_;
    CameraConfig camera_;
    
public:
    Configuration() = default;
    
    // Getters
    const RenderConfig& render() const { return render_; }
    const TileConfig& tile() const { return tile_; }
    const CacheConfig& cache() const { return cache_; }
    const MeshConfig& mesh() const { return mesh_; }
    const CameraConfig& camera() const { return camera_; }
    
    // Setters for builder pattern
    Configuration& setRender(const RenderConfig& config) {
        render_ = config;
        return *this;
    }
    
    Configuration& setTile(const TileConfig& config) {
        tile_ = config;
        return *this;
    }
    
    Configuration& setCache(const CacheConfig& config) {
        cache_ = config;
        return *this;
    }
    
    Configuration& setMesh(const MeshConfig& config) {
        mesh_ = config;
        return *this;
    }
    
    Configuration& setCamera(const CameraConfig& config) {
        camera_ = config;
        return *this;
    }

    // Auto-detect max zoom from WMTS server
    bool autoDetectMaxZoom(std::shared_ptr<ILogger> logger = nullptr) {
        auto result = WMTSCapabilities::getMaxZoomLevel(
            tile_.capabilitiesUrl,
            tile_.userAgent,
            tile_.downloadTimeoutSeconds,
            logger
        );

        if (result.isOk()) {
            tile_.maxZoomLevel = result.value();
            return true;
        }
        return false;
    }

    // Validation
    bool validate(std::string& errorMessage) const {
        if (render_.windowWidth <= 0 || render_.windowHeight <= 0) {
            errorMessage = "Invalid window dimensions";
            return false;
        }
        if (tile_.minZoomLevel < 0 || tile_.maxZoomLevel > 20) {
            errorMessage = "Invalid zoom level range";
            return false;
        }
        if (tile_.minZoomLevel > tile_.maxZoomLevel) {
            errorMessage = "Min zoom level cannot exceed max zoom level";
            return false;
        }
        if (cache_.directory.empty()) {
            errorMessage = "Cache directory cannot be empty";
            return false;
        }
        if (mesh_.subdivisions < 4 || mesh_.subdivisions > 512) {
            errorMessage = "Subdivisions must be between 4 and 512";
            return false;
        }
        return true;
    }
};

} // namespace globe