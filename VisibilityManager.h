#pragma once

#include "Frustum.h"
#include "MeshGenerator.h"
#include "ITileProvider.h"
#include <vector>
#include <algorithm>
#define _USE_MATH_DEFINES
#include <math.h>

namespace globe {

struct VisibleTile {
    TileCoord coord;
    double distanceToCamera;
    bool isLoaded;
    
    bool operator<(const VisibleTile& other) const {
        return distanceToCamera < other.distanceToCamera;
    }
};

class VisibilityManager {
private:
    Frustum frustum_;
    MeshGenerator& meshGenerator_;

public:
    explicit VisibilityManager(MeshGenerator& meshGen)
        : meshGenerator_(meshGen) {}
    
    void updateFrustum(const glm::mat4& viewProjection) {
        frustum_.extract(viewProjection);
    }
    
    bool isVisible(const SpherePatch& patch, const glm::vec3& cameraPosition) const {
        // Backface culling first (cheap test)
        glm::dvec3 tileNormal = glm::normalize(patch.center);
        glm::dvec3 viewDir = glm::normalize(glm::dvec3(cameraPosition) - patch.center);
        double dotProduct = glm::dot(tileNormal, viewDir);

        if (dotProduct < -0.1) {
            return false;  // Facing away from camera
        }

        // Then frustum culling
        return frustum_.sphereInFrustum(
            glm::vec3(patch.center),
            static_cast<float>(patch.radius)
        );
    }
    
    bool isTileVisible(const TileCoord& coord, const glm::vec3& cameraPosition) const {
        glm::dvec3 center = meshGenerator_.calculateTileCenter(coord);
        double radius = meshGenerator_.calculateTileRadius(coord.z);

        // Backface culling - skip tiles on back side of globe
        // Check if tile center is facing toward camera
        glm::dvec3 tileNormal = glm::normalize(center);  // Normal points outward from sphere
        glm::dvec3 viewDir = glm::normalize(glm::dvec3(cameraPosition) - center);
        double dotProduct = glm::dot(tileNormal, viewDir);

        // If normal and view direction are opposite (dot < 0), tile faces away
        if (dotProduct < -0.1) {
            return false;
        }

        return frustum_.sphereInFrustum(
            glm::vec3(center),
            static_cast<float>(radius)
        );
    }
    
    std::vector<VisibleTile> getVisibleTiles(
        int zoomLevel,
        const glm::vec3& cameraPosition,
        bool sortByDistance = true
    ) const {
        std::vector<VisibleTile> visible;

        int tilesAtZoom = 1 << zoomLevel;
        visible.reserve(tilesAtZoom * tilesAtZoom / 4); // Estimate: ~25% visible

        // Brute force with early rejection (backface + frustum culling)
        for (int y = 0; y < tilesAtZoom; ++y) {
            for (int x = 0; x < tilesAtZoom; ++x) {
                TileCoord coord{zoomLevel, x, y};

                if (isTileVisible(coord, cameraPosition)) {
                    glm::dvec3 tileCenter = meshGenerator_.calculateTileCenter(coord);
                    double distance = glm::length(tileCenter - glm::dvec3(cameraPosition));

                    visible.push_back({
                        coord,
                        distance,
                        false  // Caller will update this
                    });
                }
            }
        }

        if (sortByDistance) {
            std::sort(visible.begin(), visible.end());
        }

        return visible;
    }
    
    // Get tiles to load prioritized by visibility and distance
    std::vector<TileCoord> getPrioritizedLoadList(
        int zoomLevel,
        const glm::vec3& cameraPosition,
        const std::vector<TileCoord>& alreadyLoaded,
        int maxTiles
    ) const {
        auto visible = getVisibleTiles(zoomLevel, cameraPosition, true);
        
        std::vector<TileCoord> toLoad;
        toLoad.reserve(maxTiles);
        
        for (const auto& tile : visible) {
            // Skip if already loaded
            if (std::find(alreadyLoaded.begin(), alreadyLoaded.end(), tile.coord) 
                != alreadyLoaded.end()) {
                continue;
            }
            
            toLoad.push_back(tile.coord);
            
            if (static_cast<int>(toLoad.size()) >= maxTiles) {
                break;
            }
        }
        
        return toLoad;
    }
    
    // Calculate what percentage of the globe is visible
    float calculateVisiblePercentage(int zoomLevel, const glm::vec3& cameraPosition) const {
        int totalTiles = (1 << zoomLevel) * (1 << zoomLevel);
        int visibleCount = 0;

        for (int y = 0; y < (1 << zoomLevel); ++y) {
            for (int x = 0; x < (1 << zoomLevel); ++x) {
                if (isTileVisible({zoomLevel, x, y}, cameraPosition)) {
                    visibleCount++;
                }
            }
        }

        return 100.0f * visibleCount / totalTiles;
    }
    
    const Frustum& getFrustum() const { return frustum_; }
};

} // namespace globe