#pragma once

#include "MeshGenerator.h"
#include "LODCalculator.h"
#include "VisibilityManager.h"
#include "TileManager.h"
#include "Camera.h"
#include "GLResources.h"
#include "Shader.h"
#include "Configuration.h"
#include "ILogger.h"
#include <unordered_map>
#include <memory>
#include <vector>
#include <atomic>
#include <mutex>
#include <thread>
#include <chrono>

namespace globe {

struct RenderStats {
    int currentZoom = 0;
    int visibleTiles = 0;
    int renderedTiles = 0;
    int loadedTiles = 0;
    int totalTilesAtZoom = 0;
    int pendingLoads = 0;
    float cullingPercentage = 0.0f;
    float loadPercentage = 0.0f;
};

class GlobeRenderer {
private:
    // Configuration
    Configuration config_;
    std::shared_ptr<ILogger> logger_;
    
    // Components (dependency injection)
    std::unique_ptr<MeshGenerator> meshGenerator_;
    std::unique_ptr<LODCalculator> lodCalculator_;
    std::unique_ptr<VisibilityManager> visibilityManager_;
    std::shared_ptr<TileManager> tileManager_;
    
    // Shader
    std::unique_ptr<GLShaderProgram> shader_;
    
    // Mesh patches
    std::unordered_map<TileCoord, SpherePatch> patches_;
    
    // Tile textures (RAII)
    std::unordered_map<TileCoord, GLTexture> textures_;
    
    // Current state
    int currentZoom_ = 2;
    std::vector<TileCoord> pendingLoads_;
    
    // Thread safety for async callbacks
    std::atomic<bool> isShuttingDown_{false};
    mutable std::mutex textureMutex_;
    
    // Statistics
    RenderStats stats_;
    
    void createShader() {
        const char* vertSrc = R"(
            #version 330 core
            layout (location = 0) in vec3 aPos;
            layout (location = 1) in vec2 aTexCoord;
            
            out vec2 TexCoord;
            out vec3 FragPos;
            
            uniform mat4 model;
            uniform mat4 view;
            uniform mat4 projection;
            
            void main() {
                FragPos = vec3(model * vec4(aPos, 1.0));
                TexCoord = aTexCoord;
                gl_Position = projection * view * vec4(FragPos, 1.0);
            }
        )";
        
        const char* fragSrc = R"(
            #version 330 core
            out vec4 FragColor;
            
            in vec2 TexCoord;
            in vec3 FragPos;
            
            uniform sampler2D tileTexture;
            uniform vec3 lightDir;
            
            void main() {
                vec3 norm = normalize(FragPos);
                float diff = max(dot(norm, lightDir), 0.3);
                vec4 texColor = texture(tileTexture, TexCoord);
                FragColor = vec4(texColor.rgb * diff, texColor.a);
            }
        )";
        
        shader_ = std::make_unique<GLShaderProgram>(vertSrc, fragSrc);
    }
    
    void ensurePatchGenerated(const TileCoord& coord) {
        if (patches_.find(coord) != patches_.end()) {
            return;
        }
        
        // Generate mesh
        patches_[coord] = meshGenerator_->generatePatch(coord);
        
        // Upload to GPU
        meshGenerator_->uploadToGPU(patches_[coord]);
        
        if (logger_) {
            logger_->debug("Generated patch for tile z=" + std::to_string(coord.z) +
                         " x=" + std::to_string(coord.x) + " y=" + std::to_string(coord.y));
        }
    }
    
    void processPendingLoads() {
        const int tilesPerFrame = config_.tile().tilesPerFrame;
        int loaded = 0;
        
        while (!pendingLoads_.empty() && loaded < tilesPerFrame) {
            TileCoord coord = pendingLoads_.front();
            pendingLoads_.erase(pendingLoads_.begin());
            
            ensurePatchGenerated(coord);
            
            // Request tile asynchronously
            tileManager_->getTileAsync(coord, 
                [this, coord](const TileCoord& c, Result<TileData> result) {
                    if (result.isOk()) {
                        uploadTexture(c, result.value());
                    }
                });
            
            loaded++;
        }
    }
    
    void uploadTexture(const TileCoord& coord, const TileData& tile) {
        if (isShuttingDown_) {
            return; // Don't upload during shutdown
        }
        
        GLTexture texture;
        
        GLenum format = tile.channels == 4 ? GL_RGBA : GL_RGB;
        texture.upload2D(0, format, tile.width, tile.height, format, 
                        GL_UNSIGNED_BYTE, tile.imageData.data());
        
        texture.setParameter(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        texture.setParameter(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        texture.setParameter(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        texture.setParameter(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        texture.generateMipmap();
        
        {
            std::lock_guard<std::mutex> lock(textureMutex_);
            if (!isShuttingDown_) {  // Check again after acquiring lock
                textures_[coord] = std::move(texture);
            }
        }
        
        if (logger_ && !isShuttingDown_) {
            logger_->debug("Uploaded texture for tile z=" + std::to_string(coord.z) +
                         " x=" + std::to_string(coord.x) + " y=" + std::to_string(coord.y));
        }
    }
    
public:
    GlobeRenderer(
        const Configuration& config,
        std::shared_ptr<TileManager> tileManager,
        std::shared_ptr<ILogger> logger = nullptr
    )
        : config_(config)
        , logger_(std::move(logger))
        , tileManager_(std::move(tileManager))
    {
        // Create components
        meshGenerator_ = std::make_unique<MeshGenerator>(config.mesh());
        lodCalculator_ = std::make_unique<LODCalculator>(config.tile(), config.mesh());
        visibilityManager_ = std::make_unique<VisibilityManager>(*meshGenerator_);
        
        // Create shader
        createShader();
        
        if (logger_) {
            logger_->info("GlobeRenderer initialized");
        }
    }
    
    ~GlobeRenderer() {
        isShuttingDown_ = true;
        
        // Wait a bit for pending callbacks to check the flag
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        
        if (logger_) {
            logger_->info("GlobeRenderer destroyed");
        }
    }
    
    void render(const Camera& camera, int screenWidth, int screenHeight) {
        const auto& renderConfig = config_.render();
        
        // Calculate matrices
        glm::mat4 view = camera.getViewMatrix();
        glm::mat4 projection = glm::perspective(
            glm::radians(renderConfig.fieldOfView),
            static_cast<float>(screenWidth) / screenHeight,
            renderConfig.nearPlane,
            renderConfig.farPlane
        );
        
        // Update frustum
        visibilityManager_->updateFrustum(projection * view);
        
        // Calculate LOD
        int desiredZoom = lodCalculator_->calculateZoomLevel(
            camera.getDistance(),
            renderConfig.fieldOfView,
            screenHeight
        );
        
        // Check if zoom changed
        if (desiredZoom != currentZoom_) {
            if (logger_) {
                logger_->info("Zoom level changed: " + std::to_string(currentZoom_) +
                             " -> " + std::to_string(desiredZoom));
            }
            currentZoom_ = desiredZoom;
            pendingLoads_.clear();
        }
        
        // Get visible tiles
        glm::vec3 camPos = camera.getPosition();
        auto visibleTiles = visibilityManager_->getVisibleTiles(currentZoom_, camPos, true);
        
        // Queue unloaded tiles
        std::vector<TileCoord> loaded;
        for (const auto& [coord, _] : patches_) {
            if (coord.z == currentZoom_) {
                loaded.push_back(coord);
            }
        }
        
        auto toLoad = visibilityManager_->getPrioritizedLoadList(
            currentZoom_, camPos, loaded, 100
        );
        
        for (const auto& coord : toLoad) {
            if (std::find(pendingLoads_.begin(), pendingLoads_.end(), coord) 
                == pendingLoads_.end()) {
                pendingLoads_.push_back(coord);
            }
        }
        
        // Process some pending loads
        processPendingLoads();
        
        // Render
        shader_->use();
        
        glm::mat4 model = glm::mat4(1.0f);
        shader_->setUniform("model", model);
        shader_->setUniform("view", view);
        shader_->setUniform("projection", projection);
        shader_->setUniform("lightDir", glm::normalize(glm::vec3(1.0f, 1.0f, 1.0f)));
        
        int rendered = 0;
        int visible = 0;
        
        for (auto& [coord, patch] : patches_) {
            if (coord.z != currentZoom_) continue;
            
            visible++;
            
            if (!visibilityManager_->isVisible(patch)) {
                continue;
            }
            
            rendered++;
            
            // Bind texture if available (thread-safe)
            {
                std::lock_guard<std::mutex> lock(textureMutex_);
                auto texIt = textures_.find(coord);
                if (texIt != textures_.end()) {
                    texIt->second.bind();
                }
            }
            
            // Draw
            patch.vao.bind();
            glDrawElements(GL_TRIANGLES, patch.indices.size(), GL_UNSIGNED_INT, 0);
        }
        
        // Update stats
        stats_.currentZoom = currentZoom_;
        stats_.visibleTiles = visible;
        stats_.renderedTiles = rendered;
        stats_.loadedTiles = loaded.size();
        stats_.totalTilesAtZoom = lodCalculator_->getTotalTilesAtZoom(currentZoom_);
        stats_.pendingLoads = pendingLoads_.size();
        stats_.cullingPercentage = visible > 0 ? 
            100.0f * (visible - rendered) / visible : 0.0f;
        stats_.loadPercentage = 100.0f * loaded.size() / stats_.totalTilesAtZoom;
    }
    
    const RenderStats& getStats() const { return stats_; }
    
    void printStats() const {
        if (logger_) {
            logger_->info("Render Stats:");
            logger_->info("  Zoom: " + std::to_string(stats_.currentZoom));
            logger_->info("  Loaded: " + std::to_string(stats_.loadedTiles) + "/" + 
                         std::to_string(stats_.totalTilesAtZoom) + 
                         " (" + std::to_string((int)stats_.loadPercentage) + "%)");
            logger_->info("  Pending: " + std::to_string(stats_.pendingLoads));
            logger_->info("  Rendered: " + std::to_string(stats_.renderedTiles));
            logger_->info("  Culled: " + std::to_string((int)stats_.cullingPercentage) + "%");
        }
    }
    
    void clearMeshes() {
        patches_.clear();
        
        {
            std::lock_guard<std::mutex> lock(textureMutex_);
            textures_.clear();
        }
        
        if (logger_) {
            logger_->info("Cleared all meshes and textures");
        }
    }
};

} // namespace globe
