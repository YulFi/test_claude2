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
    int frameCount_ = 0;

    // Track camera state to detect changes
    glm::quat lastRotation_;
    float lastDistance_ = -1.0f;
    int lastZoom_ = -1;
    std::vector<VisibleTile> cachedVisibleTiles_;
    bool visibilityDirty_ = true;

    // Background visibility calculation thread
    std::thread visibilityThread_;
    std::atomic<bool> visibilityThreadRunning_{false};
    std::atomic<bool> visibilityUpdateRequested_{false};
    std::mutex visibilityMutex_;
    std::condition_variable visibilityCv_;

    // Shared data for visibility thread
    struct VisibilityRequest {
        int zoomLevel;
        glm::vec3 cameraPosition;
        glm::quat cameraRotation;
        float cameraDistance;
        std::vector<TileCoord> loadedTiles;
    };
    VisibilityRequest pendingRequest_;
    VisibilityRequest currentRequest_;
    std::vector<TileCoord> cachedPendingLoads_;  // Calculated in background

    // Thread safety for async callbacks
    std::atomic<bool> isShuttingDown_{false};
    mutable std::mutex textureMutex_;

    // Statistics
    RenderStats stats_;

    void visibilityWorkerThread() {
        while (visibilityThreadRunning_) {
            VisibilityRequest request;
            bool hasWork = false;

            // Wait for work
            {
                std::unique_lock<std::mutex> lock(visibilityMutex_);
                visibilityCv_.wait(lock, [this] {
                    return visibilityUpdateRequested_.load() || !visibilityThreadRunning_;
                });

                if (!visibilityThreadRunning_) break;

                if (visibilityUpdateRequested_) {
                    request = pendingRequest_;
                    visibilityUpdateRequested_ = false;
                    hasWork = true;
                }
            }

            if (hasWork && visibilityThreadRunning_) {
                // Calculate visibility (expensive operation - runs in background)
                auto visible = visibilityManager_->getVisibleTiles(
                    request.zoomLevel,
                    request.cameraPosition,
                    true
                );

                if (!visibilityThreadRunning_) break;

                // Calculate prioritized load list (also expensive - runs in background)
                auto toLoad = visibilityManager_->getPrioritizedLoadList(
                    request.zoomLevel,
                    request.cameraPosition,
                    request.loadedTiles,
                    100
                );

                if (!visibilityThreadRunning_) break;

                // Update cached results
                {
                    std::lock_guard<std::mutex> lock(visibilityMutex_);
                    cachedVisibleTiles_ = std::move(visible);
                    cachedPendingLoads_ = std::move(toLoad);
                    currentRequest_ = request;
                }

                if (logger_ && visibilityThreadRunning_) {
                    logger_->debug("Background visibility: " + std::to_string(cachedVisibleTiles_.size()) +
                                 " visible, " + std::to_string(cachedPendingLoads_.size()) + " to load");
                }
            }
        }
    }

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

                // Add yellow debug border
                float borderWidth = 0.01;
                bool isBorder = TexCoord.x < borderWidth || TexCoord.x > (1.0 - borderWidth) ||
                                TexCoord.y < borderWidth || TexCoord.y > (1.0 - borderWidth);

                if (isBorder) {
                    FragColor = vec4(1.0, 1.0, 0.0, 1.0); // Yellow border
                } else {
                    FragColor = vec4(texColor.rgb * diff, texColor.a);
                }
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
                    } else if (logger_ && !isShuttingDown_) {
                        logger_->warning("Failed to load tile z=" + std::to_string(c.z) +
                                       " x=" + std::to_string(c.x) + " y=" + std::to_string(c.y) +
                                       ": " + result.error().message);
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
        , lastRotation_(1.0f, 0.0f, 0.0f, 0.0f)  // Initialize to identity quaternion
    {
        // Create components
        meshGenerator_ = std::make_unique<MeshGenerator>(config.mesh());
        lodCalculator_ = std::make_unique<LODCalculator>(config.tile(), config.mesh());
        visibilityManager_ = std::make_unique<VisibilityManager>(*meshGenerator_);

        // Create shader
        createShader();

        // Start background visibility thread
        visibilityThreadRunning_ = true;
        visibilityThread_ = std::thread(&GlobeRenderer::visibilityWorkerThread, this);

        if (logger_) {
            logger_->info("GlobeRenderer initialized with background visibility thread");
        }
    }
    
    ~GlobeRenderer() {
        isShuttingDown_ = true;

        // Stop visibility thread
        visibilityThreadRunning_ = false;
        visibilityUpdateRequested_ = false;
        visibilityCv_.notify_all();

        if (visibilityThread_.joinable()) {
            visibilityThread_.join();
        }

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
        
        // Update frustum and cache view/projection matrices for ray casting
        visibilityManager_->updateViewProjection(view, projection, screenWidth, screenHeight);
        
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

            int oldZoom = currentZoom_;
            currentZoom_ = desiredZoom;
            pendingLoads_.clear();
            visibilityDirty_ = true;  // Force visibility recalculation

            // Clear old patches and textures from previous zoom level to save memory
            std::vector<TileCoord> toRemove;
            for (const auto& [coord, _] : patches_) {
                if (coord.z != currentZoom_) {
                    toRemove.push_back(coord);
                }
            }

            for (const auto& coord : toRemove) {
                patches_.erase(coord);
                {
                    std::lock_guard<std::mutex> lock(textureMutex_);
                    textures_.erase(coord);
                }
            }

            if (logger_ && !toRemove.empty()) {
                logger_->info("Cleared " + std::to_string(toRemove.size()) +
                             " patches from zoom level " + std::to_string(oldZoom));
            }
        }
        
        // Check if camera state changed (rotation or zoom)
        glm::vec3 camPos = camera.getPosition();
        glm::quat currentRotation = camera.getRotation();
        float currentDistance = camera.getDistance();

        // Detect significant changes
        // Use dot product to compare quaternions (more robust than component comparison)
        float dotProduct = glm::abs(glm::dot(currentRotation, lastRotation_));
        bool rotationChanged = dotProduct < 0.9999f;  // Angle changed by more than ~0.8 degrees

        bool distanceChanged = glm::abs(currentDistance - lastDistance_) > 10.0f;  // 10km threshold
        bool zoomChanged = (currentZoom_ != lastZoom_);

        // Count loaded tiles (needed for stats)
        std::vector<TileCoord> loaded;
        for (const auto& [coord, _] : patches_) {
            if (coord.z == currentZoom_) {
                loaded.push_back(coord);
            }
        }

        // Only request visibility recalculation if something changed
        if (visibilityDirty_ || rotationChanged || distanceChanged || zoomChanged) {
            // Request background visibility calculation
            {
                std::lock_guard<std::mutex> lock(visibilityMutex_);
                pendingRequest_.zoomLevel = currentZoom_;
                pendingRequest_.cameraPosition = camPos;
                pendingRequest_.cameraRotation = currentRotation;
                pendingRequest_.cameraDistance = currentDistance;
                pendingRequest_.loadedTiles = loaded;  // Pass loaded tiles to background thread
                visibilityUpdateRequested_ = true;
            }
            visibilityCv_.notify_one();

            lastRotation_ = currentRotation;
            lastDistance_ = currentDistance;
            lastZoom_ = currentZoom_;
            visibilityDirty_ = false;
        }

        // Use cached results from background thread (thread-safe read)
        std::vector<VisibleTile> visibleTiles;
        std::vector<TileCoord> toLoad;
        {
            std::lock_guard<std::mutex> lock(visibilityMutex_);
            visibleTiles = cachedVisibleTiles_;
            toLoad = cachedPendingLoads_;
        }

        // Update load queue with background-calculated results
        if (!toLoad.empty()) {
            pendingLoads_.clear();
            for (const auto& coord : toLoad) {
                pendingLoads_.push_back(coord);
            }

            if (logger_) {
                logger_->debug("Visible: " + std::to_string(visibleTiles.size()) +
                             ", Pending loads: " + std::to_string(pendingLoads_.size()));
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

            if (!visibilityManager_->isVisible(patch, camPos)) {
                continue;
            }

            // Bind texture if available (thread-safe)
            bool hasTexture = false;
            {
                std::lock_guard<std::mutex> lock(textureMutex_);
                auto texIt = textures_.find(coord);
                if (texIt != textures_.end()) {
                    texIt->second.bind();
                    hasTexture = true;
                }
            }

            // Only render if texture is loaded
            if (!hasTexture) {
                continue;
            }

            rendered++;

            // Draw
            patch.vao.bind();
            glDrawElements(GL_TRIANGLES, patch.indices.size(), GL_UNSIGNED_INT, 0);
        }

        // Periodically clean up patches on back side of globe (every 60 frames)
        frameCount_++;
        if (frameCount_ >= 60) {
            frameCount_ = 0;

            std::vector<TileCoord> toRemove;
            for (const auto& [coord, patch] : patches_) {
                if (coord.z == currentZoom_ && !visibilityManager_->isVisible(patch, camPos)) {
                    // Keep track of tiles that are not visible
                    toRemove.push_back(coord);
                }
            }

            // Only remove if we have excessive patches (more than 2x what should be visible)
            int maxReasonable = lodCalculator_->getTotalTilesAtZoom(currentZoom_) / 2;
            if (static_cast<int>(patches_.size()) > maxReasonable && !toRemove.empty()) {
                for (const auto& coord : toRemove) {
                    patches_.erase(coord);
                    {
                        std::lock_guard<std::mutex> lock(textureMutex_);
                        textures_.erase(coord);
                    }
                }

                if (logger_) {
                    logger_->debug("Cleaned up " + std::to_string(toRemove.size()) +
                                  " invisible patches at zoom " + std::to_string(currentZoom_));
                }
            }
        }

        // Update stats
        stats_.currentZoom = currentZoom_;
        stats_.visibleTiles = visibleTiles.size();  // Use background-calculated visibility
        stats_.renderedTiles = rendered;
        stats_.loadedTiles = loaded.size();
        stats_.totalTilesAtZoom = lodCalculator_->getTotalTilesAtZoom(currentZoom_);
        stats_.pendingLoads = pendingLoads_.size();
        stats_.cullingPercentage = stats_.visibleTiles > 0 ?
            100.0f * (stats_.visibleTiles - rendered) / stats_.visibleTiles : 0.0f;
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
