#pragma once

#include "ITileProvider.h"
#include "GLResources.h"
#include "Configuration.h"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <vector>
#include <memory>
#include <unordered_map>
#include <mutex>
#define _USE_MATH_DEFINES
#include <math.h>

namespace globe {

// Shared GPU geometry for an entire latitude band
struct SharedLatitudeBandGPU {
    // GPU resources (created lazily on render thread!)
    std::unique_ptr<GLVertexArray> vao;
    std::unique_ptr<GLBuffer> vbo;
    std::unique_ptr<GLBuffer> ebo;
    size_t indexCount = 0;
    glm::dvec3 referenceCenter;
    double radius = 0.0;
    bool isUploaded = false;

    // Temporary CPU storage for upload (cleared after GPU upload)
    std::vector<float> tempVertices;
    std::vector<unsigned int> tempIndices;
};

struct SpherePatch {
    TileCoord coord;

    // Reference to shared GPU resources (NOT owned - just a pointer!)
    std::shared_ptr<SharedLatitudeBandGPU> sharedGPU;

    // Per-tile transformation matrix (rotation around Y-axis)
    glm::mat4 modelMatrix = glm::mat4(1.0f);

    // Bounding sphere for culling (transformed from reference)
    glm::dvec3 center;
    double radius;

    bool isUploaded = false;
};

// Reference geometry for a latitude band (y coordinate at a given zoom)
struct LatitudeBandGeometry {
    std::vector<float> referenceVertices;  // At longitude 0 (x=0)
    std::vector<unsigned int> indices;     // Same for all tiles
    glm::dvec3 referenceCenter;
    double radius;
    std::shared_ptr<SharedLatitudeBandGPU> gpuResources;  // Shared GPU buffers
};

class MeshGenerator {
private:
    MeshConfig config_;

    // Cache of reference geometries per zoom level and Y coordinate
    // Key: (zoomLevel << 16) | yCoord
    std::unordered_map<uint32_t, LatitudeBandGeometry> latitudeBandCache_;
    mutable std::mutex cacheMutex_;
    
    double mercatorToLat(double y, int z) const {
        int tilesAtZoom = 1 << z;
        double n = M_PI - 2.0 * M_PI * y / tilesAtZoom;
        return 180.0 / M_PI * atan(0.5 * (exp(n) - exp(-n)));
    }

    uint32_t makeCacheKey(int zoomLevel, int yCoord) const {
        return (static_cast<uint32_t>(zoomLevel) << 16) | static_cast<uint32_t>(yCoord);
    }

    // Generate reference geometry for a latitude band (at x=0, longitude 0)
    // Note: GPU upload must happen on render thread, so gpuResources will be null here
    LatitudeBandGeometry generateReferenceBand(int zoomLevel, int yCoord) {
        LatitudeBandGeometry band;
        band.gpuResources = nullptr;  // Will be created on render thread

        int tilesAtZoom = 1 << zoomLevel;

        // Calculate latitude bounds (same for all X at this Y)
        double latMax = mercatorToLat(yCoord, zoomLevel);
        double latMin = mercatorToLat(yCoord + 1, zoomLevel);

        // Reference longitude bounds (first tile, x=0: from -180 to next)
        double lonMin = -180.0;
        double lonMax = -180.0 + (360.0 / tilesAtZoom);

        // Generate reference vertices
        const int subdivisions = config_.subdivisions;
        band.referenceVertices.reserve((subdivisions + 1) * (subdivisions + 1) * 5);

        for (int i = 0; i <= subdivisions; ++i) {
            for (int j = 0; j <= subdivisions; ++j) {
                double lat = latMin + (latMax - latMin) * i / subdivisions;
                double lon = lonMin + (lonMax - lonMin) * j / subdivisions;

                // Convert to radians
                double latRad = lat * M_PI / 180.0;
                double lonRad = lon * M_PI / 180.0;

                // Spherical to Cartesian
                double x = config_.earthRadiusKm * cos(latRad) * cos(lonRad);
                double y = config_.earthRadiusKm * sin(latRad);
                double z = -config_.earthRadiusKm * cos(latRad) * sin(lonRad);

                // Position
                band.referenceVertices.push_back(static_cast<float>(x));
                band.referenceVertices.push_back(static_cast<float>(y));
                band.referenceVertices.push_back(static_cast<float>(z));

                // Texture coordinates (always same)
                float u = static_cast<float>(j) / subdivisions;
                float v = static_cast<float>(i) / subdivisions;
                band.referenceVertices.push_back(u);
                band.referenceVertices.push_back(v);
            }
        }

        // Generate indices (same for all tiles)
        band.indices.reserve(subdivisions * subdivisions * 6);

        for (int i = 0; i < subdivisions; ++i) {
            for (int j = 0; j < subdivisions; ++j) {
                int idx = i * (subdivisions + 1) + j;

                // First triangle
                band.indices.push_back(idx);
                band.indices.push_back(idx + 1);
                band.indices.push_back(idx + subdivisions + 1);

                // Second triangle
                band.indices.push_back(idx + 1);
                band.indices.push_back(idx + subdivisions + 2);
                band.indices.push_back(idx + subdivisions + 1);
            }
        }

        // Calculate reference center and radius
        glm::dvec3 sum(0.0);
        int vertexCount = 0;

        for (size_t i = 0; i < band.referenceVertices.size(); i += 5) {
            sum.x += band.referenceVertices[i];
            sum.y += band.referenceVertices[i + 1];
            sum.z += band.referenceVertices[i + 2];
            vertexCount++;
        }

        band.referenceCenter = sum / static_cast<double>(vertexCount);

        // Calculate radius
        band.radius = 0.0;
        for (size_t i = 0; i < band.referenceVertices.size(); i += 5) {
            glm::dvec3 pos(band.referenceVertices[i],
                          band.referenceVertices[i + 1],
                          band.referenceVertices[i + 2]);
            double dist = glm::length(pos - band.referenceCenter);
            if (dist > band.radius) {
                band.radius = dist;
            }
        }

        return band;
    }

    // Get or create reference geometry for a latitude band
    const LatitudeBandGeometry& getReferenceBand(int zoomLevel, int yCoord) {
        uint32_t key = makeCacheKey(zoomLevel, yCoord);

        // Fast path: check without lock
        {
            std::lock_guard<std::mutex> lock(cacheMutex_);
            auto it = latitudeBandCache_.find(key);
            if (it != latitudeBandCache_.end()) {
                return it->second;
            }
        }

        // Slow path: generate and cache
        LatitudeBandGeometry band = generateReferenceBand(zoomLevel, yCoord);

        std::lock_guard<std::mutex> lock(cacheMutex_);
        auto result = latitudeBandCache_.emplace(key, std::move(band));
        return result.first->second;
    }
    
public:
    explicit MeshGenerator(const MeshConfig& config) : config_(config) {}

    SpherePatch generatePatch(const TileCoord& coord) {
        SpherePatch patch;
        patch.coord = coord;

        // Get reference geometry for this latitude band (cached!)
        const LatitudeBandGeometry& refBand = getReferenceBand(coord.z, coord.y);

        // Calculate rotation angle around Y-axis
        int tilesAtZoom = 1 << coord.z;
        double anglePerTile = 360.0 / tilesAtZoom;
        double rotationAngle = coord.x * anglePerTile;  // degrees
        double rotationRad = rotationAngle * M_PI / 180.0;

        // Store model matrix for GPU rendering
        patch.modelMatrix = glm::rotate(glm::mat4(1.0f),
                                        static_cast<float>(rotationRad),
                                        glm::vec3(0.0f, 1.0f, 0.0f));

        // Store reference to shared GPU resources (will be created on render thread)
        // Note: Need mutable access to create GPU resources
        std::lock_guard<std::mutex> lock(cacheMutex_);
        LatitudeBandGeometry& mutableRefBand = const_cast<LatitudeBandGeometry&>(refBand);
        if (!mutableRefBand.gpuResources) {
            mutableRefBand.gpuResources = std::make_shared<SharedLatitudeBandGPU>();
            mutableRefBand.gpuResources->referenceCenter = refBand.referenceCenter;
            mutableRefBand.gpuResources->radius = refBand.radius;

            // Store CPU data in the shared GPU object for initial upload
            // (This is only done once per latitude band, not per tile!)
            mutableRefBand.gpuResources->tempVertices = refBand.referenceVertices;
            mutableRefBand.gpuResources->tempIndices = refBand.indices;

            // DEBUG: Verify data was copied
            if (mutableRefBand.gpuResources->tempVertices.empty() || mutableRefBand.gpuResources->tempIndices.empty()) {
                throw std::runtime_error("CRITICAL: tempVertices or tempIndices empty after copy! verts=" +
                    std::to_string(refBand.referenceVertices.size()) + " -> " +
                    std::to_string(mutableRefBand.gpuResources->tempVertices.size()));
            }
        }
        patch.sharedGPU = mutableRefBand.gpuResources;

        // Calculate transformed bounding sphere
        glm::vec4 centerVec(refBand.referenceCenter.x,
                           refBand.referenceCenter.y,
                           refBand.referenceCenter.z,
                           1.0f);
        glm::vec4 rotatedCenter = patch.modelMatrix * centerVec;
        patch.center = glm::dvec3(rotatedCenter.x, rotatedCenter.y, rotatedCenter.z);
        patch.radius = refBand.radius;

        return patch;
    }

    glm::dvec3 calculateTileCenter(const TileCoord& coord) const {
        int tilesAtZoom = 1 << coord.z;
        double lonMin = (coord.x * 360.0 / tilesAtZoom) - 180.0;
        double lonMax = ((coord.x + 1) * 360.0 / tilesAtZoom) - 180.0;
        double lonCenter = (lonMin + lonMax) / 2.0;
        
        double latMax = mercatorToLat(coord.y, coord.z);
        double latMin = mercatorToLat(coord.y + 1, coord.z);
        double latCenter = (latMin + latMax) / 2.0;
        
        double latRad = latCenter * M_PI / 180.0;
        double lonRad = lonCenter * M_PI / 180.0;
        
        double x = config_.earthRadiusKm * cos(latRad) * cos(lonRad);
        double y = config_.earthRadiusKm * sin(latRad);
        double z = -config_.earthRadiusKm * cos(latRad) * sin(lonRad);
        
        return glm::dvec3(x, y, z);
    }
    
    double calculateTileRadius(int zoomLevel) const {
        // Calculate the maximum angular extent of a tile
        // Tiles are square in lon/lat space but distorted on sphere
        int tilesAtZoom = 1 << zoomLevel;
        double lonAngle = 360.0 / tilesAtZoom * M_PI / 180.0;  // radians

        // Latitude range in Mercator (worst case at equator where tiles are largest)
        double latAngle = lonAngle;  // Approximate: tiles are roughly square in degrees

        // Chord length for the tile diagonal (Pythagorean on sphere surface)
        // For small angles: chord ≈ radius × angle
        // Diagonal angle = sqrt(lon² + lat²)
        double diagonalAngle = sqrt(lonAngle * lonAngle + latAngle * latAngle);

        // Bounding sphere radius = half the diagonal chord length
        // Add generous margin for hierarchical culling (30%) to ensure children are fully contained
        return config_.earthRadiusKm * sin(diagonalAngle / 2.0) * 1.3;
    }
};

} // namespace globe