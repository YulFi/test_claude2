#pragma once

#include "Frustum.h"
#include "MeshGenerator.h"
#include "ITileProvider.h"
#include <vector>
#include <algorithm>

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
    
    bool isVisible(const SpherePatch& patch) const {
        return frustum_.sphereInFrustum(
            glm::vec3(patch.center), 
            static_cast<float>(patch.radius)
        );
    }
    
    bool isTileVisible(const TileCoord& coord) const {
        glm::dvec3 center = meshGenerator_.calculateTileCenter(coord);
        double radius = meshGenerator_.calculateTileRadius(coord.z);
        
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
        
        for (int y = 0; y < tilesAtZoom; ++y) {
            for (int x = 0; x < tilesAtZoom; ++x) {
                TileCoord coord{zoomLevel, x, y};
                
                if (isTileVisible(coord)) {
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
    float calculateVisiblePercentage(int zoomLevel) const {
        int totalTiles = (1 << zoomLevel) * (1 << zoomLevel);
        int visibleCount = 0;
        
        for (int y = 0; y < (1 << zoomLevel); ++y) {
            for (int x = 0; x < (1 << zoomLevel); ++x) {
                if (isTileVisible({zoomLevel, x, y})) {
                    visibleCount++;
                }
            }
        }
        
        return 100.0f * visibleCount / totalTiles;
    }
    
    const Frustum& getFrustum() const { return frustum_; }
};

} // namespace globe