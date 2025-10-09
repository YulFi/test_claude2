#pragma once

#include "Configuration.h"
#include <glm/glm.hpp>
#define _USE_MATH_DEFINES
#include <math.h>
#include <algorithm>

namespace globe {

class LODCalculator {
private:
    TileConfig tileConfig_;
    MeshConfig meshConfig_;
    
    // Cache last calculation to avoid redundant work
    struct CachedLOD {
        float cameraDistance = -1.0f;
        float fov = -1.0f;
        int screenHeight = -1;
        int zoomLevel = -1;
        bool valid = false;
    };
    
    mutable CachedLOD cache_;
    
public:
    LODCalculator(const TileConfig& tileConfig, const MeshConfig& meshConfig)
        : tileConfig_(tileConfig), meshConfig_(meshConfig) {}

    // Calculate the size of one screen pixel on the globe surface (in km/pixel)
    float getScreenPixelSizeKm(float cameraDistance, float fovDegrees, int screenHeight) const {
        // Distance to surface
        float distanceToSurface = cameraDistance - static_cast<float>(meshConfig_.earthRadiusKm);
        if (distanceToSurface < 1.0f) distanceToSurface = 1.0f;

        // Calculate the height of the viewport at the surface distance
        // Using FOV: height = 2 * distance * tan(fov/2)
        float fovRadians = glm::radians(fovDegrees);
        float viewportHeightKm = 2.0f * distanceToSurface * std::tan(fovRadians / 2.0f);

        // Divide by screen height in pixels
        float kmPerPixel = viewportHeightKm / screenHeight;

        return kmPerPixel;
    }

    // Calculate the resolution of a tile at a given zoom level (in km/pixel)
    // Assumes 256x256 pixel tiles
    float getTilePixelSizeKm(int zoomLevel) const {
        // Earth's circumference
        float circumference = 2.0f * M_PI * static_cast<float>(meshConfig_.earthRadiusKm);

        // Number of tiles at this zoom level (along equator)
        int tilesAtZoom = 1 << zoomLevel;

        // Size of one tile in km (at equator)
        float tileSizeKm = circumference / tilesAtZoom;

        // Tile is 256x256 pixels (standard tile size)
        float kmPerPixel = tileSizeKm / tileConfig_.tileSize;

        return kmPerPixel;
    }

    int calculateZoomLevel(float cameraDistance, float fovDegrees, int screenHeight) const {
        // Check cache
        const float epsilon = 0.01f;
        if (cache_.valid &&
            std::abs(cameraDistance - cache_.cameraDistance) < epsilon &&
            std::abs(fovDegrees - cache_.fov) < epsilon &&
            screenHeight == cache_.screenHeight) {
            return cache_.zoomLevel;
        }

        // Use fixed distance thresholds for discrete zoom levels
        // These match the distances set by wheel zoom for 1:1 pixel mapping
        static const struct {
            int zoom;
            float minDistance;
        } zoomThresholds[] = {
            {1, 30000.0f},
            {2, 15000.0f},
            {3, 8500.0f},
            {4, 6750.0f},
            {5, 6475.0f},
            {6, 6437.0f},
            {7, 6417.0f},
            {8, 6407.0f},
            {9, 6402.0f},
            {10, 6398.0f},
            {11, 6396.0f},
            {12, 6394.0f},
            {13, 6392.5f},
            {14, 6391.5f},
            {15, 6390.7f},
            {16, 6390.3f},
            {17, 6390.15f},
            {18, 6390.05f},
            {19, 6389.95f},
            {20, 6389.0f}
        };

        int bestZoom = tileConfig_.minZoomLevel;

        // Find the zoom level based on distance thresholds
        for (int i = 0; i < 20; ++i) {
            if (zoomThresholds[i].zoom > tileConfig_.maxZoomLevel) break;

            if (cameraDistance >= zoomThresholds[i].minDistance) {
                bestZoom = zoomThresholds[i].zoom;
                break;
            }
        }

        // If distance is very close, use highest zoom
        if (cameraDistance < 6390.0f && tileConfig_.maxZoomLevel >= 20) {
            bestZoom = 20;
        }

        // Update cache
        cache_.cameraDistance = cameraDistance;
        cache_.fov = fovDegrees;
        cache_.screenHeight = screenHeight;
        cache_.zoomLevel = bestZoom;
        cache_.valid = true;

        return bestZoom;
    }
    
    float estimateTilePixelSize(int zoomLevel, float cameraDistance,
                                float fovDegrees, int screenHeight) const {
        float fovRadians = glm::radians(fovDegrees);
        float distanceToSurface = cameraDistance - static_cast<float>(meshConfig_.earthRadiusKm);
        if (distanceToSurface < 1.0f) distanceToSurface = 1.0f;
        
        float circumference = 2.0f * M_PI * static_cast<float>(meshConfig_.earthRadiusKm);
        float tileArcLength = circumference / (1 << zoomLevel);
        float angularSize = tileArcLength / distanceToSurface;
        
        return angularSize * screenHeight / fovRadians;
    }
    
    int getTotalTilesAtZoom(int zoomLevel) const {
        int tilesAtZoom = 1 << zoomLevel;
        return tilesAtZoom * tilesAtZoom;
    }
    
    void invalidateCache() {
        cache_.valid = false;
    }
    
    // Get optimal zoom for specific distance (for quick jumping)
    int getOptimalZoomForDistance(float distance) const {
        // Precomputed mappings for quick zoom
        struct ZoomDistance {
            int zoom;
            float distance;
        };

        static const ZoomDistance mappings[] = {
            {1, 40000.0f},
            {2, 25000.0f},
            {3, 15000.0f},
            {4, 10000.0f},
            {5, 8000.0f},
            {6, 7200.0f},
            {7, 6800.0f},
            {8, 6500.0f},
            {9, 6350.0f},
            {10, 6250.0f},
            {11, 6180.0f},
            {12, 6130.0f},
            {13, 6090.0f},
            {14, 6060.0f},
            {15, 6040.0f},
            {16, 6025.0f},
            {17, 6015.0f},
            {18, 6008.0f},
            {19, 6004.0f},
            {20, 6002.0f}
        };

        // Find closest mapping
        int bestZoom = tileConfig_.minZoomLevel;
        float minDiff = std::abs(distance - mappings[0].distance);

        for (const auto& mapping : mappings) {
            if (mapping.zoom > tileConfig_.maxZoomLevel) break;

            float diff = std::abs(distance - mapping.distance);
            if (diff < minDiff) {
                minDiff = diff;
                bestZoom = mapping.zoom;
            }
        }

        return std::clamp(bestZoom, tileConfig_.minZoomLevel, tileConfig_.maxZoomLevel);
    }
};

} // namespace globe