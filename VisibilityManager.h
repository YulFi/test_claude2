#pragma once

#include "Frustum.h"
#include "MeshGenerator.h"
#include "ITileProvider.h"
#include <vector>
#include <algorithm>
#include <optional>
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

    // Cache for view and projection matrices
    glm::mat4 lastViewMatrix_;
    glm::mat4 lastProjectionMatrix_;
    int lastViewportWidth_ = 0;
    int lastViewportHeight_ = 0;

public:
    explicit VisibilityManager(MeshGenerator& meshGen)
        : meshGenerator_(meshGen) {}
    
    void updateFrustum(const glm::mat4& viewProjection) {
        frustum_.extract(viewProjection);
    }

    void updateViewProjection(const glm::mat4& view, const glm::mat4& projection, int viewportWidth, int viewportHeight) {
        lastViewMatrix_ = view;
        lastProjectionMatrix_ = projection;
        lastViewportWidth_ = viewportWidth;
        lastViewportHeight_ = viewportHeight;
        updateFrustum(projection * view);
    }

    // Ray-sphere intersection (returns distance along ray, or nullopt if no hit)
    std::optional<double> raySphereIntersect(const glm::dvec3& rayOrigin, const glm::dvec3& rayDir, double sphereRadius) const {
        // Sphere is centered at origin
        // Solve: |rayOrigin + t * rayDir|^2 = sphereRadius^2

        double a = glm::dot(rayDir, rayDir);
        double b = 2.0 * glm::dot(rayOrigin, rayDir);
        double c = glm::dot(rayOrigin, rayOrigin) - sphereRadius * sphereRadius;

        double discriminant = b * b - 4.0 * a * c;

        if (discriminant < 0.0) {
            return std::nullopt;  // No intersection
        }

        // Return closest intersection (in front of camera)
        double t1 = (-b - sqrt(discriminant)) / (2.0 * a);
        double t2 = (-b + sqrt(discriminant)) / (2.0 * a);

        if (t1 > 0.0) return t1;  // Closest hit
        if (t2 > 0.0) return t2;  // Inside sphere, return exit point

        return std::nullopt;  // Both hits behind camera
    }

    // Convert 3D point on sphere to longitude/latitude
    void cartesianToLonLat(const glm::dvec3& point, double& lonDeg, double& latDeg) const {
        // Normalize to unit sphere
        glm::dvec3 normalized = glm::normalize(point);

        // Latitude: asin(y)
        latDeg = glm::degrees(asin(normalized.y));

        // Longitude: atan2(-z, x)  (note: -z because our z is inverted)
        lonDeg = glm::degrees(atan2(-normalized.z, normalized.x));
    }

    // Convert lon/lat to tile coordinates at given zoom
    TileCoord lonLatToTile(double lonDeg, double latDeg, int zoomLevel) const {
        int tilesAtZoom = 1 << zoomLevel;

        // Longitude to X (simple linear mapping)
        double xFloat = (lonDeg + 180.0) / 360.0 * tilesAtZoom;
        int x = static_cast<int>(floor(xFloat));
        x = std::clamp(x, 0, tilesAtZoom - 1);

        // Latitude to Y (Web Mercator projection)
        double latRad = glm::radians(latDeg);
        double yFloat = (1.0 - log(tan(latRad) + 1.0 / cos(latRad)) / M_PI) / 2.0 * tilesAtZoom;
        int y = static_cast<int>(floor(yFloat));
        y = std::clamp(y, 0, tilesAtZoom - 1);

        return TileCoord{zoomLevel, x, y};
    }

    // Get ray direction for a screen pixel in normalized device coordinates
    glm::dvec3 getRayDirection(double ndcX, double ndcY) const {
        // NDC: -1 to +1 in both X and Y
        // Inverse projection
        glm::mat4 invProj = glm::inverse(lastProjectionMatrix_);
        glm::mat4 invView = glm::inverse(lastViewMatrix_);

        // Transform NDC to view space
        glm::vec4 rayClip(ndcX, ndcY, -1.0f, 1.0f);  // -1 = near plane
        glm::vec4 rayView = invProj * rayClip;
        rayView = glm::vec4(rayView.x, rayView.y, -1.0f, 0.0f);  // Direction in view space

        // Transform to world space
        glm::vec4 rayWorld = invView * rayView;

        return glm::normalize(glm::dvec3(rayWorld.x, rayWorld.y, rayWorld.z));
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

        // Get camera position in world space
        glm::dvec3 camPos = glm::dvec3(cameraPosition);

        // Cast rays from 4 corners of viewport to find visible tile bounds
        // NDC corners: (-1, -1), (+1, -1), (+1, +1), (-1, +1)
        struct Corner {
            double ndcX, ndcY;
        };
        Corner corners[] = {
            {-1.0, -1.0},  // Bottom-left
            {+1.0, -1.0},  // Bottom-right
            {+1.0, +1.0},  // Top-right
            {-1.0, +1.0}   // Top-left
        };

        double earthRadius = meshGenerator_.calculateTileRadius(0) / 1.3;  // Approximate earth radius

        // Find min/max tile coordinates by casting corner rays
        int minX = 1 << zoomLevel;
        int maxX = 0;
        int minY = 1 << zoomLevel;
        int maxY = 0;
        int hitsFound = 0;

        for (const auto& corner : corners) {
            glm::dvec3 rayDir = getRayDirection(corner.ndcX, corner.ndcY);
            auto hit = raySphereIntersect(camPos, rayDir, earthRadius);

            if (hit) {
                hitsFound++;
                // Convert hit point to lon/lat
                glm::dvec3 hitPoint = camPos + rayDir * (*hit);
                double lon, lat;
                cartesianToLonLat(hitPoint, lon, lat);

                // Convert to tile coordinates
                TileCoord tileCoord = lonLatToTile(lon, lat, zoomLevel);

                // Update bounds
                minX = std::min(minX, tileCoord.x);
                maxX = std::max(maxX, tileCoord.x);
                minY = std::min(minY, tileCoord.y);
                maxY = std::max(maxY, tileCoord.y);
            }
        }

        int tilesAtZoom = 1 << zoomLevel;

        // If no corners hit the globe, camera is too close (inside or very near)
        // Fall back to using frustum culling on a broader search
        if (hitsFound == 0) {
            // Camera very close - just check all tiles (will still use frustum culling below)
            // This is only for very close zoom where there are relatively few tiles visible anyway
            minX = 0;
            maxX = tilesAtZoom - 1;
            minY = 0;
            maxY = tilesAtZoom - 1;
        } else if (hitsFound < 4) {
            // Some corners hit, some don't - camera at edge of globe
            // Expand bounds more generously
            int expandBy = tilesAtZoom / 8; // 12.5% of total
            minX = std::max(0, minX - expandBy);
            maxX = std::min(tilesAtZoom - 1, maxX + expandBy);
            minY = std::max(0, minY - expandBy);
            maxY = std::min(tilesAtZoom - 1, maxY + expandBy);
        } else {
            // All corners hit - normal case, add small margin
            minX = std::max(0, minX - 1);
            maxX = std::min(tilesAtZoom - 1, maxX + 1);
            minY = std::max(0, minY - 1);
            maxY = std::min(tilesAtZoom - 1, maxY + 1);
        }

        // Estimate visible tiles (much smaller region now!)
        int estimatedCount = (maxX - minX + 1) * (maxY - minY + 1);
        visible.reserve(estimatedCount);

        // Iterate only within the bounded region
        for (int y = minY; y <= maxY; ++y) {
            for (int x = minX; x <= maxX; ++x) {
                TileCoord coord{zoomLevel, x, y};

                // Still do frustum + backface culling for accuracy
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