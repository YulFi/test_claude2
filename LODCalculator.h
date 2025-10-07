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
    
    int calculateZoomLevel(float cameraDistance, float fovDegrees, int screenHeight) const {
        // Check cache
        const float epsilon = 0.01f;
        if (cache_.valid && 
            std::abs(cameraDistance - cache_.cameraDistance) < epsilon &&
            std::abs(fovDegrees - cache_.fov) < epsilon &&
            screenHeight == cache_.screenHeight) {
            return cache_.zoomLevel;
        }
        
        float fovRadians = glm::radians(fovDegrees);
        
        // Distance from camera to sphere surface
        float distanceToSurface = cameraDistance - static_cast<float>(meshConfig_.earthRadiusKm);
        if (distanceToSurface < 100.0f) {
            distanceToSurface = 100.0f;
        }
        
        // Start from minimum zoom and increase until tiles are small enough
        int bestZoom = tileConfig_.minZoomLevel;
        
        for (int z = tileConfig_.minZoomLevel; z <= tileConfig_.maxZoomLevel; ++z) {
            // Arc length covered by one tile at this zoom level
            float circumference = 2.0f * M_PI * static_cast<float>(meshConfig_.earthRadiusKm);
            float tileArcLength = circumference / (1 << z);
            
            // Angular size as seen from camera
            float angularSize = tileArcLength / distanceToSurface;
            
            // Size in pixels on screen
            float tilePixels = angularSize * screenHeight / fovRadians;
            
            // Target: tiles should be between 256-512 pixels
            // If tiles are getting small, use this zoom level
            if (tilePixels <= 512.0f) {
                bestZoom = z;
                break;
            }
            
            bestZoom = z; // Use highest zoom if none fit criteria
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
        if (distanceToSurface < 100.0f) distanceToSurface = 100.0f;
        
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
            {9, 6300.0f}
        };
        
        // Find closest mapping
        int bestZoom = tileConfig_.minZoomLevel;
        float minDiff = std::abs(distance - mappings[0].distance);
        
        for (const auto& mapping : mappings) {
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