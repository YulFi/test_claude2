#pragma once

#include "ITileProvider.h"
#include "GLResources.h"
#include "Configuration.h"
#include <glm/glm.hpp>
#include <vector>
#include <memory>
#define _USE_MATH_DEFINES
#include <math.h>

namespace globe {

struct SpherePatch {
    TileCoord coord;
    
    // Mesh data
    std::vector<float> vertices;      // Interleaved: pos(3) + uv(2)
    std::vector<unsigned int> indices;
    
    // OpenGL resources (RAII)
    GLVertexArray vao;
    GLBuffer vbo;
    GLBuffer ebo;
    
    // Bounding sphere for culling
    glm::dvec3 center;
    double radius;
    
    bool isUploaded = false;
};

class MeshGenerator {
private:
    MeshConfig config_;
    
    double mercatorToLat(double y, int z) const {
        int tilesAtZoom = 1 << z;
        double n = M_PI - 2.0 * M_PI * y / tilesAtZoom;
        return 180.0 / M_PI * atan(0.5 * (exp(n) - exp(-n)));
    }
    
    void calculateBoundingSphere(SpherePatch& patch) const {
        // Calculate center
        glm::dvec3 sum(0.0);
        int vertexCount = 0;
        
        for (size_t i = 0; i < patch.vertices.size(); i += 5) {
            sum.x += patch.vertices[i];
            sum.y += patch.vertices[i + 1];
            sum.z += patch.vertices[i + 2];
            vertexCount++;
        }
        
        patch.center = sum / static_cast<double>(vertexCount);
        
        // Calculate radius (max distance from center)
        patch.radius = 0.0;
        for (size_t i = 0; i < patch.vertices.size(); i += 5) {
            glm::dvec3 pos(patch.vertices[i], 
                          patch.vertices[i + 1], 
                          patch.vertices[i + 2]);
            double dist = glm::length(pos - patch.center);
            if (dist > patch.radius) {
                patch.radius = dist;
            }
        }
    }
    
public:
    explicit MeshGenerator(const MeshConfig& config) : config_(config) {}
    
    SpherePatch generatePatch(const TileCoord& coord) {
        SpherePatch patch;
        patch.coord = coord;
        
        int tilesAtZoom = 1 << coord.z;
        
        // Calculate longitude bounds
        double lonMin = (coord.x * 360.0 / tilesAtZoom) - 180.0;
        double lonMax = ((coord.x + 1) * 360.0 / tilesAtZoom) - 180.0;
        
        // Calculate latitude bounds (Web Mercator)
        double latMax = mercatorToLat(coord.y, coord.z);
        double latMin = mercatorToLat(coord.y + 1, coord.z);
        
        // Generate vertices
        const int subdivisions = config_.subdivisions;
        patch.vertices.reserve((subdivisions + 1) * (subdivisions + 1) * 5);
        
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
                patch.vertices.push_back(static_cast<float>(x));
                patch.vertices.push_back(static_cast<float>(y));
                patch.vertices.push_back(static_cast<float>(z));
                
                // Texture coordinates
                float u = static_cast<float>(j) / subdivisions;
                float v = static_cast<float>(i) / subdivisions;
                patch.vertices.push_back(u);
                patch.vertices.push_back(v);
            }
        }
        
        // Generate indices
        patch.indices.reserve(subdivisions * subdivisions * 6);
        
        for (int i = 0; i < subdivisions; ++i) {
            for (int j = 0; j < subdivisions; ++j) {
                int idx = i * (subdivisions + 1) + j;
                
                // First triangle
                patch.indices.push_back(idx);
                patch.indices.push_back(idx + 1);
                patch.indices.push_back(idx + subdivisions + 1);
                
                // Second triangle
                patch.indices.push_back(idx + 1);
                patch.indices.push_back(idx + subdivisions + 2);
                patch.indices.push_back(idx + subdivisions + 1);
            }
        }
        
        // Calculate bounding sphere
        calculateBoundingSphere(patch);
        
        return patch;
    }
    
    void uploadToGPU(SpherePatch& patch) {
        if (patch.isUploaded) return;
        
        // Upload vertex data
        patch.vbo.data(GL_ARRAY_BUFFER, 
                      patch.vertices.size() * sizeof(float),
                      patch.vertices.data(),
                      GL_STATIC_DRAW);
        
        // Upload index data
        patch.ebo.data(GL_ELEMENT_ARRAY_BUFFER,
                      patch.indices.size() * sizeof(unsigned int),
                      patch.indices.data(),
                      GL_STATIC_DRAW);
        
        // Setup VAO
        patch.vao.bind();
        patch.vbo.bind(GL_ARRAY_BUFFER);
        patch.ebo.bind(GL_ELEMENT_ARRAY_BUFFER);
        
        // Position attribute (location 0)
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(0);
        
        // Texture coordinate attribute (location 1)
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), 
                            (void*)(3 * sizeof(float)));
        glEnableVertexAttribArray(1);
        
        patch.vao.unbind();
        
        patch.isUploaded = true;
        
        // Free CPU memory after upload
        patch.vertices.clear();
        patch.vertices.shrink_to_fit();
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
        // Add small margin for Mercator distortion
        return config_.earthRadiusKm * sin(diagonalAngle / 2.0) * 1.1;
    }
};

} // namespace globe