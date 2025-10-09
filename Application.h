#pragma once

#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include "Configuration.h"
#include "Camera.h"
#include "SmoothGlobeRenderer.h"
#include "InputController.h"
#include "TileManager.h"
#include "NetworkProviderHTTP2.h"
#include "MemoryCache.h"
#include "DiskCache.h"
#include "ILogger.h"
#include <memory>
#include <string>
#include <stdexcept>

namespace globe {

class Application {
private:
    Configuration config_;
    std::shared_ptr<ILogger> logger_;
    
    GLFWwindow* window_ = nullptr;
    std::unique_ptr<Camera> camera_;
    std::unique_ptr<SmoothGlobeRenderer> renderer_;
    std::unique_ptr<InputController> input_;
    std::shared_ptr<TileManager> tileManager_;
    
    bool running_ = true;
    double lastFrameTime_ = 0.0;
    double lastStatsTime_ = 0.0;
    int frameCount_ = 0;
    float avgFPS_ = 0.0f;
    
    // GLFW callbacks (static because GLFW requires C function pointers)
    static void errorCallback(int error, const char* description) {
        fprintf(stderr, "GLFW Error %d: %s\n", error, description);
    }
    
    static void framebufferSizeCallback(GLFWwindow* window, int width, int height) {
        glViewport(0, 0, width, height);
        
        auto* app = static_cast<Application*>(glfwGetWindowUserPointer(window));
        if (app && app->input_) {
            app->input_->updateWindowSize(width, height);
        }
    }
    
    static void mouseButtonCallback(GLFWwindow* window, int button, int action, int mods) {
        auto* app = static_cast<Application*>(glfwGetWindowUserPointer(window));
        if (app && app->input_) {
            app->input_->onMouseButton(button, action, mods);
        }
    }
    
    static void cursorPosCallback(GLFWwindow* window, double xpos, double ypos) {
        auto* app = static_cast<Application*>(glfwGetWindowUserPointer(window));
        if (app && app->input_) {
            app->input_->onCursorPos(xpos, ypos);
        }
    }
    
    static void scrollCallback(GLFWwindow* window, double xoffset, double yoffset) {
        auto* app = static_cast<Application*>(glfwGetWindowUserPointer(window));
        if (app && app->input_) {
            app->input_->onScroll(xoffset, yoffset);
        }
    }
    
    static void keyCallback(GLFWwindow* window, int key, int scancode, int action, int mods) {
        auto* app = static_cast<Application*>(glfwGetWindowUserPointer(window));
        if (app && app->input_) {
            app->input_->onKey(key, scancode, action, mods);
        }
    }
    
    void initializeGLFW() {
        glfwSetErrorCallback(errorCallback);
        
        if (!glfwInit()) {
            throw std::runtime_error("Failed to initialize GLFW");
        }
        
        const auto& renderConfig = config_.render();
        
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        
        if (renderConfig.msaaSamples > 0) {
            glfwWindowHint(GLFW_SAMPLES, renderConfig.msaaSamples);
        }
        
        window_ = glfwCreateWindow(
            renderConfig.windowWidth,
            renderConfig.windowHeight,
            "WMTS Globe Renderer - Production",
            nullptr,
            nullptr
        );
        
        if (!window_) {
            glfwTerminate();
            throw std::runtime_error("Failed to create GLFW window");
        }
        
        glfwMakeContextCurrent(window_);
        glfwSetWindowUserPointer(window_, this);
        
        // Set callbacks
        glfwSetFramebufferSizeCallback(window_, framebufferSizeCallback);
        glfwSetMouseButtonCallback(window_, mouseButtonCallback);
        glfwSetCursorPosCallback(window_, cursorPosCallback);
        glfwSetScrollCallback(window_, scrollCallback);
        glfwSetKeyCallback(window_, keyCallback);
        
        if (renderConfig.enableVSync) {
            glfwSwapInterval(1);
        } else {
            glfwSwapInterval(0);
        }
        
        if (logger_) {
            logger_->info("GLFW initialized: " + 
                         std::to_string(renderConfig.windowWidth) + "x" +
                         std::to_string(renderConfig.windowHeight));
        }
    }
    
    void initializeOpenGL() {
        if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) {
            throw std::runtime_error("Failed to initialize GLAD");
        }
        
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(GL_CCW);
        
        if (config_.render().msaaSamples > 0) {
            glEnable(GL_MULTISAMPLE);
        }
        
        if (logger_) {
            logger_->info("OpenGL initialized: " + 
                         std::string((const char*)glGetString(GL_VERSION)));
            logger_->info("GPU: " + 
                         std::string((const char*)glGetString(GL_RENDERER)));
        }
    }
    
    void initializeComponents() {
        // Create logger if not provided
        if (!logger_) {
            logger_ = std::make_shared<ConsoleLogger>();
        }
        
        // Create camera
        const auto& cameraConfig = config_.camera();
        camera_ = std::make_unique<Camera>(
            cameraConfig.initialDistance,
            cameraConfig.minDistance,
            cameraConfig.maxDistance,
            cameraConfig.zoomSpeed
        );
        
        // Create tile management system
        const auto& cacheConfig = config_.cache();
        const auto& tileConfig = config_.tile();
        
        auto memoryCache = std::make_shared<MemoryCache>(
            cacheConfig.maxMemoryCacheSizeMB * 1024 * 1024,
            logger_
        );
        
        auto diskCache = std::make_shared<DiskCache>(
            cacheConfig.directory,
            cacheConfig.maxDiskCacheSizeMB * 1024 * 1024,
            logger_
        );
        
        auto networkProvider = std::make_shared<NetworkProviderHTTP2>(
            tileConfig,
            logger_
        );
        
        tileManager_ = std::make_shared<TileManager>(
            networkProvider,
            memoryCache,
            diskCache,
            logger_
        );
        
        // Create renderer
        renderer_ = std::make_unique<SmoothGlobeRenderer>(
            config_,
            tileManager_,
            logger_
        );
        
        // Create input controller
        const auto& renderConfig = config_.render();
        input_ = std::make_unique<InputController>(
            *camera_,
            window_,
            renderConfig.windowWidth,
            renderConfig.windowHeight
        );
        
        if (logger_) {
            logger_->info("All components initialized");
        }
    }
    
    void mainLoop() {
        lastFrameTime_ = glfwGetTime();
        lastStatsTime_ = glfwGetTime();
        
        while (!glfwWindowShouldClose(window_) && running_) {
            double currentTime = glfwGetTime();
            double deltaTime = currentTime - lastFrameTime_;
            lastFrameTime_ = currentTime;
            frameCount_++;
            
            // Clear screen
            glClearColor(0.05f, 0.05f, 0.1f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            
            // Get window size
            int width, height;
            glfwGetFramebufferSize(window_, &width, &height);
            glViewport(0, 0, width, height);

            // Render
            renderer_->render(*camera_, width, height);
            
            // Update stats and window title
            if (currentTime - lastStatsTime_ > 2.0) {
                avgFPS_ = frameCount_ / (currentTime - lastStatsTime_);
                
                // Print stats
                if (logger_) {
                    logger_->info("FPS: " + std::to_string((int)avgFPS_));
                    renderer_->printStats();
                    tileManager_->printStats();
                }
                
                // Update window title
                const auto& stats = renderer_->getStats();
                std::string title = "WMTS Globe | FPS: " + std::to_string((int)avgFPS_) +
                                  " | Zoom: " + std::to_string(stats.currentZoom) +
                                  " | Distance: " + std::to_string((int)camera_->getDistance()) + "km" +
                                  " | Visible: " + std::to_string(stats.visibleTiles) +
                                  " | Drawn: " + std::to_string(stats.renderedTiles);

                if (stats.pendingLoads > 0) {
                    title += " | Loading: " + std::to_string(stats.pendingLoads);
                }

                glfwSetWindowTitle(window_, title.c_str());
                
                lastStatsTime_ = currentTime;
                frameCount_ = 0;
            }
            
            glfwSwapBuffers(window_);
            glfwPollEvents();
        }
    }
    
    void shutdown() {
        if (logger_) {
            logger_->info("Shutting down...");
        }
        
        // Cleanup in reverse order of initialization
        input_.reset();
        renderer_.reset();
        tileManager_.reset();
        camera_.reset();
        
        if (window_) {
            glfwDestroyWindow(window_);
            window_ = nullptr;
        }
        
        glfwTerminate();
        
        if (logger_) {
            logger_->info("Shutdown complete");
        }
    }
    
public:
    explicit Application(const Configuration& config)
        : config_(config)
    {
        // Validate configuration
        std::string error;
        if (!config_.validate(error)) {
            throw std::invalid_argument("Invalid configuration: " + error);
        }
    }
    
    ~Application() {
        if (window_) {
            shutdown();
        }
    }
    
    int run() {
        try {
            // Initialize in order
            initializeGLFW();
            initializeOpenGL();
            initializeComponents();
            
            if (logger_) {
                logger_->info("=== Application Started ===");
                logger_->info("Controls:");
                logger_->info("  Mouse drag: Rotate globe");
                logger_->info("  Mouse wheel: Zoom");
                logger_->info("  Keys 1-9: Jump to zoom level");
                logger_->info("  ESC: Exit");
            }
            
            // Run main loop
            mainLoop();
            
            // Cleanup
            shutdown();
            
            return 0;
            
        } catch (const std::exception& e) {
            if (logger_) {
                logger_->critical("Fatal error: " + std::string(e.what()));
            } else {
                fprintf(stderr, "Fatal error: %s\n", e.what());
            }
            return 1;
        }
    }
    
    void stop() {
        running_ = false;
    }
    
    void setLogger(std::shared_ptr<ILogger> logger) {
        logger_ = std::move(logger);
    }
};

} // namespace globe