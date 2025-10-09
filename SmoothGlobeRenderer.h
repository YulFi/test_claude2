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
#include <unordered_set>
#include <memory>
#include <vector>
#include <queue>
#include <atomic>
#include <mutex>
#include <thread>
#include <chrono>

namespace globe
{

struct RenderStats
{
    int currentZoom = 0;
    int visibleTiles = 0;
    int renderedTiles = 0;
    int loadedTiles = 0;
    int totalTilesAtZoom = 0;
    int pendingLoads = 0;
    int pendingMeshUploads = 0;
    int pendingTextureUploads = 0;
    float cullingPercentage = 0.0f;
    float loadPercentage = 0.0f;
    float lastFrameTimeMs = 0.0f;
    float meshUploadTimeMs = 0.0f;
    float textureUploadTimeMs = 0.0f;
};

// Background mesh generation task
struct MeshTask
{
    TileCoord coord;
    int priority;

    bool operator<(const MeshTask& other) const {
        return priority < other.priority;  // Higher priority first
    }
};

struct CompletedMesh
{
    TileCoord coord;
    SpherePatch patch;
};

// Async mesh generator with C++20 jthread
class AsyncMeshGenerator
{
private:
    std::unique_ptr<MeshGenerator> generator_;
    std::vector<std::jthread> workers_;
    std::priority_queue<MeshTask> taskQueue_;
    std::unordered_set<TileCoord> queuedTasks_;  // O(1) duplicate check
    std::queue<CompletedMesh> completedQueue_;
    mutable std::mutex taskMutex_;
    mutable std::mutex completedMutex_;
    std::condition_variable taskCV_;
    std::shared_ptr<ILogger> logger_;

    void workerThread(std::stop_token stopToken) {
        while (!stopToken.stop_requested()) {
            MeshTask task;

            {
                std::unique_lock<std::mutex> lock(taskMutex_);
                taskCV_.wait(lock, [this, &stopToken]() {
                    return !taskQueue_.empty() || stopToken.stop_requested();
                });

                if (stopToken.stop_requested()) break;
                if (taskQueue_.empty()) continue;

                task = taskQueue_.top();
                taskQueue_.pop();
                queuedTasks_.erase(task.coord);
            }

            // Generate mesh OFF render thread (expensive operation)
            auto patch = generator_->generatePatch(task.coord);

            {
                std::lock_guard<std::mutex> lock(completedMutex_);
                completedQueue_.push({task.coord, std::move(patch)});
            }

            if (logger_) {
                logger_->debug("Background generated mesh for tile z=" + std::to_string(task.coord.z) +
                             " x=" + std::to_string(task.coord.x) + " y=" + std::to_string(task.coord.y));
            }
        }
    }

public:
    AsyncMeshGenerator(const MeshConfig& config, std::shared_ptr<ILogger> logger = nullptr)
        : logger_(std::move(logger))
    {
        generator_ = std::make_unique<MeshGenerator>(config);

        // Create worker threads (C++20 jthread auto-joins on destruction)
        unsigned int threadCount = std::max(1u, std::thread::hardware_concurrency() / 2);
        for (unsigned int i = 0; i < threadCount; ++i) {
            workers_.emplace_back([this](std::stop_token st) { workerThread(st); });
        }

        if (logger_) {
            logger_->info("AsyncMeshGenerator started with " + std::to_string(threadCount) + " worker threads");
        }
    }

    ~AsyncMeshGenerator() {
        // Request stop for all threads
        for (auto& worker : workers_) {
            worker.request_stop();
        }
        // Wake up all threads waiting on condition variable
        taskCV_.notify_all();
        // jthread will auto-join here
    }

    void requestMesh(const TileCoord& coord, int priority = 0) {
        std::lock_guard<std::mutex> lock(taskMutex_);

        // O(1) duplicate check
        if (queuedTasks_.find(coord) != queuedTasks_.end()) {
            return;  // Already queued
        }

        taskQueue_.push({coord, priority});
        queuedTasks_.insert(coord);
        taskCV_.notify_one();
    }

    std::vector<CompletedMesh> getCompletedMeshes(int maxCount = 100) {
        std::lock_guard<std::mutex> lock(completedMutex_);

        std::vector<CompletedMesh> result;
        result.reserve(std::min(maxCount, static_cast<int>(completedQueue_.size())));

        while (!completedQueue_.empty() && result.size() < static_cast<size_t>(maxCount)) {
            result.push_back(std::move(completedQueue_.front()));
            completedQueue_.pop();
        }

        return result;
    }

    size_t pendingCount() const {
        std::lock_guard<std::mutex> lock(taskMutex_);
        return taskQueue_.size();
    }

    size_t completedCount() const {
        std::lock_guard<std::mutex> lock(completedMutex_);
        return completedQueue_.size();
    }

    void clear() {
        {
            std::lock_guard<std::mutex> lock(taskMutex_);
            taskQueue_ = std::priority_queue<MeshTask>();
            queuedTasks_.clear();
        }
        {
            std::lock_guard<std::mutex> lock(completedMutex_);
            completedQueue_ = std::queue<CompletedMesh>();
        }
    }
};

struct TextureUploadTask
{
    TileCoord coord;
    TileData data;
};

class SmoothGlobeRenderer
{
private:
    // Configuration
    Configuration config_;
    std::shared_ptr<ILogger> logger_;

    // Components
    std::unique_ptr<MeshGenerator> meshGenerator_;  // Keep alive for VisibilityManager
    std::unique_ptr<AsyncMeshGenerator> asyncMeshGen_;
    std::unique_ptr<LODCalculator> lodCalculator_;
    std::unique_ptr<VisibilityManager> visibilityManager_;
    std::shared_ptr<TileManager> tileManager_;

    // Shader
    std::unique_ptr<GLShaderProgram> shader_;

    // Mesh patches (only accessed from render thread after upload)
    std::unordered_map<TileCoord, SpherePatch> patches_;

    // Tile textures
    std::unordered_map<TileCoord, GLTexture> textures_;

    // Upload queues (render thread only)
    std::queue<CompletedMesh> meshUploadQueue_;
    std::queue<TextureUploadTask> textureUploadQueue_;

    // Current state
    int currentZoom_ = 2;
    std::unordered_set<TileCoord> pendingLoads_;  // O(1) lookup

    // Thread safety for async callbacks
    std::atomic<bool> isShuttingDown_{ false };
    mutable std::mutex textureQueueMutex_;

    // Background visibility calculation
    std::jthread visibilityThread_;
    std::atomic<bool> visibilityUpdateRequested_{false};
    mutable std::mutex visibilityMutex_;
    std::condition_variable visibilityCv_;

    struct VisibilityRequest {
        int zoomLevel;
        glm::vec3 cameraPosition;
        std::vector<TileCoord> loadedTiles;
    };
    VisibilityRequest pendingRequest_;
    std::vector<TileCoord> cachedPendingLoads_;
    std::vector<VisibleTile> cachedVisibleTiles_;

    // Frame time budgets (milliseconds)
    const float MESH_UPLOAD_BUDGET_MS = 4.0f;
    const float TEXTURE_UPLOAD_BUDGET_MS = 8.0f;

    // Statistics
    RenderStats stats_;

    void visibilityWorkerThread(std::stop_token stopToken) {
        while (!stopToken.stop_requested()) {
            VisibilityRequest request;
            bool hasWork = false;

            // Wait for work
            {
                std::unique_lock<std::mutex> lock(visibilityMutex_);
                visibilityCv_.wait(lock, [this, &stopToken] {
                    return visibilityUpdateRequested_.load() || stopToken.stop_requested();
                });

                if (stopToken.stop_requested()) break;

                if (visibilityUpdateRequested_) {
                    request = pendingRequest_;
                    visibilityUpdateRequested_ = false;
                    hasWork = true;
                }
            }

            if (hasWork && !stopToken.stop_requested()) {
                // Calculate visibility (expensive operation - runs in background)
                auto visible = visibilityManager_->getVisibleTiles(
                    request.zoomLevel,
                    request.cameraPosition,
                    true
                );

                if (stopToken.stop_requested()) break;

                // Calculate prioritized load list (also expensive - runs in background)
                auto toLoad = visibilityManager_->getPrioritizedLoadList(
                    request.zoomLevel,
                    request.cameraPosition,
                    request.loadedTiles,
                    100
                );

                if (stopToken.stop_requested()) break;

                // Update cached results
                {
                    std::lock_guard<std::mutex> lock(visibilityMutex_);
                    cachedVisibleTiles_ = std::move(visible);
                    cachedPendingLoads_ = std::move(toLoad);
                }

                if (logger_) {
                    logger_->info("Background visibility at zoom " + std::to_string(request.zoomLevel) +
                                 ": " + std::to_string(cachedVisibleTiles_.size()) +
                                 " visible, " + std::to_string(cachedPendingLoads_.size()) + " to load" +
                                 " (loaded=" + std::to_string(request.loadedTiles.size()) + ")");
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

    void uploadMeshToGPU(SpherePatch& patch) {
        if (patch.isUploaded) return;
        if (!patch.sharedGPU) {
            if (logger_) {
                logger_->error("uploadMeshToGPU: patch has no sharedGPU!");
            }
            return;
        }

        // Upload shared GPU resources only once per latitude band
        if (!patch.sharedGPU->isUploaded) {
            // CRITICAL CHECK: Ensure we have data to upload
            if (patch.sharedGPU->tempVertices.empty() || patch.sharedGPU->tempIndices.empty()) {
                if (logger_) {
                    logger_->error("CRITICAL: Trying to upload empty buffers! verts=" +
                                 std::to_string(patch.sharedGPU->tempVertices.size()) +
                                 ", indices=" + std::to_string(patch.sharedGPU->tempIndices.size()));
                }
                return;
            }

            if (logger_) {
                logger_->info("Uploading SHARED mesh to GPU: " +
                             std::to_string(patch.sharedGPU->tempVertices.size() / 5) + " vertices, " +
                             std::to_string(patch.sharedGPU->tempIndices.size()) + " indices");
            }

            // Create OpenGL objects on render thread (MUST be done here, not on background thread!)
            patch.sharedGPU->vao = std::make_unique<GLVertexArray>();
            patch.sharedGPU->vbo = std::make_unique<GLBuffer>();
            patch.sharedGPU->ebo = std::make_unique<GLBuffer>();

            // Upload vertex data to shared VBO
            patch.sharedGPU->vbo->data(GL_ARRAY_BUFFER,
                                       patch.sharedGPU->tempVertices.size() * sizeof(float),
                                       patch.sharedGPU->tempVertices.data(),
                                       GL_STATIC_DRAW);

            // Upload index data to shared EBO
            patch.sharedGPU->ebo->data(GL_ELEMENT_ARRAY_BUFFER,
                                       patch.sharedGPU->tempIndices.size() * sizeof(unsigned int),
                                       patch.sharedGPU->tempIndices.data(),
                                       GL_STATIC_DRAW);

            patch.sharedGPU->indexCount = patch.sharedGPU->tempIndices.size();

            // Setup shared VAO
            patch.sharedGPU->vao->bind();
            patch.sharedGPU->vbo->bind(GL_ARRAY_BUFFER);
            patch.sharedGPU->ebo->bind(GL_ELEMENT_ARRAY_BUFFER);

            // Position attribute (location 0) - interleaved format: [x,y,z,u,v, ...]
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
            glEnableVertexAttribArray(0);

            // Texture coordinate attribute (location 1)
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                                (void*)(3 * sizeof(float)));
            glEnableVertexAttribArray(1);

            patch.sharedGPU->vao->unbind();
            patch.sharedGPU->isUploaded = true;

            if (logger_) {
                logger_->info("Upload complete: VAO=" + std::to_string(patch.sharedGPU->vao->id()) +
                             ", VBO=" + std::to_string(patch.sharedGPU->vbo->id()) +
                             ", EBO=" + std::to_string(patch.sharedGPU->ebo->id()));
            }

            // Free CPU memory after upload
            patch.sharedGPU->tempVertices.clear();
            patch.sharedGPU->tempVertices.shrink_to_fit();
            patch.sharedGPU->tempIndices.clear();
            patch.sharedGPU->tempIndices.shrink_to_fit();
        }

        // Mark this patch as uploaded (no per-tile GPU resources needed!)
        patch.isUploaded = true;
    }

    void processUploadQueues() {
        using namespace std::chrono;
        auto uploadStart = high_resolution_clock::now();

        // Time-sliced mesh upload
        int meshCount = 0;
        while (!meshUploadQueue_.empty()) {
            auto elapsed = duration_cast<duration<float, std::milli>>(
                high_resolution_clock::now() - uploadStart).count();

            if (elapsed > MESH_UPLOAD_BUDGET_MS) break;

            CompletedMesh mesh = std::move(meshUploadQueue_.front());
            meshUploadQueue_.pop();

            // Move patch from background thread (already has sharedGPU and modelMatrix set!)
            SpherePatch& renderThreadPatch = mesh.patch;

            // Upload to GPU (will reuse shared resources if already uploaded)
            uploadMeshToGPU(renderThreadPatch);

            // Store in patches map
            patches_[mesh.coord] = std::move(renderThreadPatch);
            meshCount++;

            if (logger_ && meshCount == 1) {
                logger_->debug("First mesh stored: coord(" + std::to_string(mesh.coord.z) + "," +
                             std::to_string(mesh.coord.x) + "," + std::to_string(mesh.coord.y) +
                             "), hasSharedGPU=" + std::to_string(renderThreadPatch.sharedGPU != nullptr) +
                             ", isUploaded=" + std::to_string(renderThreadPatch.isUploaded));
            }
        }

        stats_.meshUploadTimeMs = duration_cast<duration<float, std::milli>>(
            high_resolution_clock::now() - uploadStart).count();

        // Time-sliced texture upload
        auto texUploadStart = high_resolution_clock::now();
        int texCount = 0;

        while (true) {
            auto totalElapsed = duration_cast<duration<float, std::milli>>(
                high_resolution_clock::now() - uploadStart).count();

            if (totalElapsed > MESH_UPLOAD_BUDGET_MS + TEXTURE_UPLOAD_BUDGET_MS) break;

            // Get next task with mutex protection
            TextureUploadTask task;
            {
                std::lock_guard<std::mutex> lock(textureQueueMutex_);
                if (textureUploadQueue_.empty()) break;
                task = std::move(textureUploadQueue_.front());
                textureUploadQueue_.pop();
            }

            // Upload texture (outside mutex - expensive GPU operation)
            GLTexture texture;
            GLenum format = task.data.channels == 4 ? GL_RGBA : GL_RGB;
            texture.upload2D(0, format, task.data.width, task.data.height, format,
                           GL_UNSIGNED_BYTE, task.data.imageData.data());

            texture.setParameter(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            texture.setParameter(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            texture.setParameter(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            texture.setParameter(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            texture.generateMipmap();

            textures_[task.coord] = std::move(texture);
            texCount++;

            if (logger_ && texCount == 1) {
                logger_->debug("First texture stored: coord(" + std::to_string(task.coord.z) + "," +
                             std::to_string(task.coord.x) + "," + std::to_string(task.coord.y) + ")");
            }
        }

        stats_.textureUploadTimeMs = duration_cast<duration<float, std::milli>>(
            high_resolution_clock::now() - texUploadStart).count();

        if (logger_ && (meshCount > 0 || texCount > 0)) {
            logger_->debug("Uploaded " + std::to_string(meshCount) + " meshes, " +
                         std::to_string(texCount) + " textures (mesh=" +
                         std::to_string(stats_.meshUploadTimeMs) + "ms, tex=" +
                         std::to_string(stats_.textureUploadTimeMs) + "ms)");
        }
    }

    void processPendingLoads() {
        const int tilesPerFrame = config_.tile().tilesPerFrame;
        int requested = 0;

        auto it = pendingLoads_.begin();
        while (it != pendingLoads_.end() && requested < tilesPerFrame) {
            TileCoord coord = *it;
            it = pendingLoads_.erase(it);

            // Request mesh generation (background thread)
            asyncMeshGen_->requestMesh(coord, 100 - requested);  // Higher priority = closer

            // Request tile texture asynchronously
            tileManager_->getTileAsync(coord,
                [this, coord](const TileCoord& c, Result<TileData> result) {
                    if (isShuttingDown_) return;

                    if (result.isOk()) {
                        // Queue for render thread upload
                        std::lock_guard<std::mutex> lock(textureQueueMutex_);
                        textureUploadQueue_.push({c, result.value()});
                    }
                });

            requested++;
        }

        if (logger_ && requested > 0) {
            logger_->debug("Requested " + std::to_string(requested) + " tiles for loading");
        }

        // Collect completed meshes from background threads
        size_t pendingMeshes = asyncMeshGen_->pendingCount();
        size_t completedMeshes_count = asyncMeshGen_->completedCount();

        if (logger_ && (pendingMeshes > 0 || completedMeshes_count > 0)) {
            logger_->debug("AsyncMeshGen status: pending=" + std::to_string(pendingMeshes) +
                         ", completed=" + std::to_string(completedMeshes_count));
        }

        auto completedMeshes = asyncMeshGen_->getCompletedMeshes(tilesPerFrame);
        if (logger_ && !completedMeshes.empty()) {
            logger_->debug("Received " + std::to_string(completedMeshes.size()) + " completed meshes from background");
        }

        for (auto& mesh : completedMeshes) {
            meshUploadQueue_.push(std::move(mesh));
        }
    }

    TileCoord getParentTile(const TileCoord& coord) const {
        return TileCoord{ coord.z - 1, coord.x / 2, coord.y / 2 };
    }

    GLTexture* findBestTexture(const TileCoord& coord) {
        // Try exact match
        auto it = textures_.find(coord);
        if (it != textures_.end()) {
            return &it->second;
        }

        // Progressive loading: try parent tiles (lower resolution)
        TileCoord parent = coord;
        for (int levels = 0; levels < 3 && parent.z > 0; ++levels) {
            parent = getParentTile(parent);
            auto parentIt = textures_.find(parent);
            if (parentIt != textures_.end()) {
                return &parentIt->second;  // Show low-res while loading high-res
            }
        }

        return nullptr;  // Use placeholder/default texture
    }

public:
    SmoothGlobeRenderer(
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
        asyncMeshGen_ = std::make_unique<AsyncMeshGenerator>(config.mesh(), logger_);
        lodCalculator_ = std::make_unique<LODCalculator>(config.tile(), config.mesh());
        visibilityManager_ = std::make_unique<VisibilityManager>(*meshGenerator_);

        // Create shader
        createShader();

        // Start background visibility thread (C++20 jthread auto-joins on destruction)
        visibilityThread_ = std::jthread([this](std::stop_token st) { visibilityWorkerThread(st); });

        // Trigger initial visibility calculation in background thread to bootstrap
        {
            std::lock_guard<std::mutex> lock(visibilityMutex_);
            pendingRequest_.zoomLevel = currentZoom_;
            pendingRequest_.cameraPosition = glm::vec3(0.0f, 0.0f, 10000.0f); // Default camera position
            pendingRequest_.loadedTiles.clear();
            visibilityUpdateRequested_ = true;
        }
        visibilityCv_.notify_one();

        if (logger_) {
            logger_->info("SmoothGlobeRenderer initialized with async mesh generation and background visibility");
            logger_->info("Initial visibility calculation queued for zoom " + std::to_string(currentZoom_));
        }
    }

    ~SmoothGlobeRenderer() {
        if (logger_) {
            logger_->info("SmoothGlobeRenderer shutting down...");
        }

        isShuttingDown_ = true;

        // Stop async mesh generator first (will join worker threads)
        asyncMeshGen_.reset();

        // Stop visibility thread (request stop and wake it up)
        if (visibilityThread_.joinable()) {
            visibilityThread_.request_stop();
            visibilityCv_.notify_one();
            // jthread will auto-join here
        }

        if (logger_) {
            logger_->info("SmoothGlobeRenderer destroyed");
        }
    }

    void render(const Camera& camera, int screenWidth, int screenHeight) {
        using namespace std::chrono;
        auto frameStart = high_resolution_clock::now();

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
            currentZoom_ = desiredZoom;
            pendingLoads_.clear();
            asyncMeshGen_->clear();

            // Clear cached visibility results to force recalculation
            {
                std::lock_guard<std::mutex> lock(visibilityMutex_);
                cachedPendingLoads_.clear();
                cachedVisibleTiles_.clear();
            }
        }

        // Get camera position
        glm::vec3 camPos = camera.getPosition();

        // Count loaded tiles
        std::vector<TileCoord> loaded;
        for (const auto& [coord, _] : patches_) {
            if (coord.z == currentZoom_) {
                loaded.push_back(coord);
            }
        }

        // Request background visibility calculation
        {
            std::lock_guard<std::mutex> lock(visibilityMutex_);
            pendingRequest_.zoomLevel = currentZoom_;
            pendingRequest_.cameraPosition = camPos;
            pendingRequest_.loadedTiles = loaded;
            visibilityUpdateRequested_ = true;
        }
        visibilityCv_.notify_one();

        // Use cached results from background thread (thread-safe read)
        // All visibility calculation is now done in background thread - no sync fallback!
        std::vector<TileCoord> toLoad;
        {
            std::lock_guard<std::mutex> lock(visibilityMutex_);
            toLoad = cachedPendingLoads_;
        }

        // Update load queue with results (only from background thread)
        if (!toLoad.empty()) {
            pendingLoads_.clear();
            for (const auto& coord : toLoad) {
                pendingLoads_.insert(coord);
            }

            if (logger_) {
                static int lastLoggedZoom = -1;
                if (lastLoggedZoom != currentZoom_) {
                    logger_->info("Loading " + std::to_string(toLoad.size()) +
                                 " tiles at zoom " + std::to_string(currentZoom_));
                    lastLoggedZoom = currentZoom_;
                }
            }
        }

        // Process pending loads
        processPendingLoads();

        // Process upload queues (time-sliced)
        processUploadQueues();

        // Render with shared GPU buffers and per-tile model matrices
        shader_->use();

        // Set view and projection once (same for all tiles)
        shader_->setUniform("view", view);
        shader_->setUniform("projection", projection);
        shader_->setUniform("lightDir", glm::normalize(glm::vec3(1.0f, 1.0f, 1.0f)));

        int rendered = 0;
        int visible = 0;

        if (logger_) {
            static int debugCounter = 0;
            if (debugCounter++ == 0) {  // Log once at startup
                logger_->info("FIRST RENDER: patches_.size()=" + std::to_string(patches_.size()) +
                             ", textures_.size()=" + std::to_string(textures_.size()) +
                             ", currentZoom_=" + std::to_string(currentZoom_));
            }
        }

        for (auto& [coord, patch] : patches_) {
            if (coord.z != currentZoom_) continue;

            if (!patch.sharedGPU) {
                if (logger_) {
                    logger_->error("Patch has no sharedGPU! coord(" + std::to_string(coord.z) + "," +
                                 std::to_string(coord.x) + "," + std::to_string(coord.y) + ")");
                }
                continue;
            }

            if (!patch.sharedGPU->isUploaded) {
                if (logger_) {
                    logger_->debug("Patch sharedGPU not uploaded yet: coord(" + std::to_string(coord.z) + "," +
                                 std::to_string(coord.x) + "," + std::to_string(coord.y) + ")");
                }
                continue;
            }

            visible++;

            if (!visibilityManager_->isVisible(patch, camPos)) {
                continue;
            }

            // Bind texture if available
            bool hasTexture = false;
            auto texIt = textures_.find(coord);
            if (texIt != textures_.end()) {
                texIt->second.bind();
                hasTexture = true;
            }

            // Only render if texture is loaded
            if (!hasTexture) {
                if (rendered == 0 && logger_) {
                    logger_->debug("First visible tile has no texture: coord(" + std::to_string(coord.z) + "," +
                                 std::to_string(coord.x) + "," + std::to_string(coord.y) +
                                 "), textures_.size()=" + std::to_string(textures_.size()));
                }
                continue;
            }

            rendered++;

            // Set per-tile model matrix (rotation around Y-axis)
            shader_->setUniform("model", patch.modelMatrix);

            // Draw using shared VAO (same geometry for all tiles in this latitude band!)
            patch.sharedGPU->vao->bind();
            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(patch.sharedGPU->indexCount), GL_UNSIGNED_INT, 0);

            if (logger_ && rendered == 1) {
                // Log first tile details
                logger_->debug("First tile rendered: coord(" + std::to_string(coord.z) + "," +
                             std::to_string(coord.x) + "," + std::to_string(coord.y) +
                             "), Shared VAO=" + std::to_string(patch.sharedGPU->vao->id()) +
                             ", indices=" + std::to_string(patch.sharedGPU->indexCount) +
                             ", isUploaded=" + std::to_string(patch.isUploaded));
            }
        }

        // Update stats
        stats_.currentZoom = currentZoom_;
        stats_.visibleTiles = visible;
        stats_.renderedTiles = rendered;
        stats_.loadedTiles = loaded.size();
        stats_.totalTilesAtZoom = lodCalculator_->getTotalTilesAtZoom(currentZoom_);
        stats_.pendingLoads = pendingLoads_.size();
        stats_.pendingMeshUploads = meshUploadQueue_.size();
        {
            std::lock_guard<std::mutex> lock(textureQueueMutex_);
            stats_.pendingTextureUploads = textureUploadQueue_.size();
        }
        stats_.cullingPercentage = visible > 0 ?
            100.0f * (visible - rendered) / visible : 0.0f;
        stats_.loadPercentage = stats_.totalTilesAtZoom > 0 ?
            100.0f * loaded.size() / stats_.totalTilesAtZoom : 0.0f;

        stats_.lastFrameTimeMs = duration_cast<duration<float, std::milli>>(
            high_resolution_clock::now() - frameStart).count();

        // Debug: log rendering status every few seconds
        if (logger_) {
            static auto lastDebugTime = high_resolution_clock::now();
            auto now = high_resolution_clock::now();
            if (duration_cast<std::chrono::seconds>(now - lastDebugTime).count() >= 3) {
                logger_->debug("Render frame: patches=" + std::to_string(patches_.size()) +
                             ", textures=" + std::to_string(textures_.size()) +
                             ", visible=" + std::to_string(visible) +
                             ", rendered=" + std::to_string(rendered));
                lastDebugTime = now;
            }
        }
    }

    const RenderStats& getStats() const { return stats_; }

    void printStats() const {
        if (logger_) {
            logger_->info("Render Stats:");
            logger_->info("  Zoom: " + std::to_string(stats_.currentZoom));
            logger_->info("  Loaded: " + std::to_string(stats_.loadedTiles) + "/" +
                         std::to_string(stats_.totalTilesAtZoom) +
                         " (" + std::to_string((int)stats_.loadPercentage) + "%)");
            logger_->info("  Textures in cache: " + std::to_string(textures_.size()));
            logger_->info("  Patches in cache: " + std::to_string(patches_.size()));

            // Show visibility cache status
            size_t cachedVisSize, cachedLoadSize;
            {
                std::lock_guard<std::mutex> lock(visibilityMutex_);
                cachedVisSize = cachedVisibleTiles_.size();
                cachedLoadSize = cachedPendingLoads_.size();
            }
            logger_->info("  Cached visibility: " + std::to_string(cachedVisSize) +
                         " visible, " + std::to_string(cachedLoadSize) + " to load");

            logger_->info("  Pending: loads=" + std::to_string(stats_.pendingLoads) +
                         " meshes=" + std::to_string(stats_.pendingMeshUploads) +
                         " textures=" + std::to_string(stats_.pendingTextureUploads));
            logger_->info("  Visible/Rendered: " + std::to_string(stats_.visibleTiles) + "/" +
                         std::to_string(stats_.renderedTiles));
            logger_->info("  Culled: " + std::to_string((int)stats_.cullingPercentage) + "%");
            logger_->info("  Frame time: " + std::to_string(stats_.lastFrameTimeMs) + "ms (" +
                         std::to_string((int)(1000.0f / stats_.lastFrameTimeMs)) + " FPS)");
        }
    }

    void clearMeshes() {
        patches_.clear();
        textures_.clear();

        while (!meshUploadQueue_.empty()) meshUploadQueue_.pop();
        while (!textureUploadQueue_.empty()) textureUploadQueue_.pop();

        pendingLoads_.clear();
        asyncMeshGen_->clear();

        if (logger_) {
            logger_->info("Cleared all meshes and textures");
        }
    }
};

} // namespace globe
