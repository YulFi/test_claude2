/**
 * Example: Using LocalTileProvider to load tiles from disk
 *
 * This demonstrates how to use LocalTileProvider instead of NetworkProvider
 * for offline tile access from a local tile cache.
 */

#include "Application.h"
#include "Configuration.h"
#include "LocalTileProvider.h"
#include "MemoryCache.h"
#include "DiskCache.h"
#include "TileManager.h"
#include "ILogger.h"
#include <iostream>
#include <memory>

using namespace globe;

int main(int argc, char** argv) {
    try
    {
        // Create logger
        auto logger = std::make_shared<ConsoleLogger>();
        logger->setLevel(LogLevel::Info);

        // Create configuration
        Configuration config;

        // Configure rendering
        RenderConfig renderConfig;
        renderConfig.windowWidth = 1920;
        renderConfig.windowHeight = 1080;
        renderConfig.msaaSamples = 4;
        renderConfig.fieldOfView = 45.0f;
        renderConfig.nearPlane = 10.0f;
        renderConfig.farPlane = 100000.0f;
        renderConfig.enableVSync = true;
        renderConfig.enableFrustumCulling = true;
        config.setRender(renderConfig);

        // Configure tiles
        TileConfig tileConfig;
        tileConfig.tileSize = 256;
        tileConfig.minZoomLevel = 1;
        tileConfig.maxZoomLevel = 9;  // Adjust based on your local tile set
        tileConfig.tilesPerFrame = 10;
        config.setTile(tileConfig);

        // Configure caching (can use disk cache as secondary cache even with local provider)
        CacheConfig cacheConfig;
        cacheConfig.directory = "./tile_cache";
        cacheConfig.maxMemoryCacheSizeMB = 512;
        cacheConfig.maxDiskCacheSizeMB = 0;  // Disable disk cache since we're loading from disk already
        cacheConfig.enableDiskCache = false;
        cacheConfig.enableMemoryCache = true;
        config.setCache(cacheConfig);

        // Configure mesh
        MeshConfig meshConfig;
        meshConfig.subdivisions = 16;
        meshConfig.earthRadiusKm = 6371.0;
        config.setMesh(meshConfig);

        // Configure camera
        CameraConfig cameraConfig;
        cameraConfig.initialDistance = 15000.0f;
        cameraConfig.minDistance = 500.0f;
        cameraConfig.maxDistance = 50000.0f;
        cameraConfig.zoomSpeed = 1.0f;
        cameraConfig.rotationSensitivity = 1.0f;
        config.setCamera(cameraConfig);

        // Validate configuration
        std::string validationError;
        if (!config.validate(validationError))
        {
            logger->critical("Configuration validation failed: " + validationError);
            return 1;
        }

        logger->info("Configuration validated successfully");

        // ========================================
        // LOCAL TILE PROVIDER SETUP
        // ========================================

        // Specify the directory containing your local tiles
        // Expected structure: ./local_tiles/{z}/{x}/{y}.png
        std::string localTilesDirectory = R"(D:\dev\glfw_globe_tile_network_claude\glfw_globe\test_claude2\local_tiles)";

        // Create the local tile provider
        auto localProvider = std::make_shared<LocalTileProvider>(
            localTilesDirectory,
            logger
        );

        // Check if directory exists
        if (!localProvider->baseDirectoryExists()) {
            logger->warning("Local tiles directory does not exist: " + localTilesDirectory);
            logger->info("You can either:");
            logger->info("  1. Create the directory and add tiles manually");
            logger->info("  2. Download tiles using a tool like 'mbutil' or 'tile-downloader'");
            logger->info("Expected structure: " + localTilesDirectory + "/{z}/{x}/{y}.png");

            // Optionally create the directory
            if (localProvider->createBaseDirectory()) {
                logger->info("Created base directory. Please add tiles before running.");
                return 0;
            } else {
                logger->error("Failed to create base directory");
                return 1;
            }
        }

        // Optional: Count available tiles (can be slow for large sets)
        logger->info("Scanning for available tiles...");
        size_t tileCount = localProvider->countAvailableTiles();
        logger->info("Found " + std::to_string(tileCount) + " local tiles");

        if (tileCount == 0) {
            logger->warning("No tiles found in directory!");
            logger->info("Please add tiles in the format: {z}/{x}/{y}.png");
            return 1;
        }

        // Create memory cache
        auto memoryCache = std::make_shared<MemoryCache>(
            cacheConfig.maxMemoryCacheSizeMB * 1024 * 1024,
            logger
        );

        // Create tile manager with local provider (no disk cache needed)
        auto tileManager = std::make_shared<TileManager>(
            localProvider,    // Use local provider instead of network
            memoryCache,
            nullptr,         // No disk cache needed
            logger
        );

        // Create and configure application
        Application app(config);
        app.setLogger(logger);

        // Replace the default tile manager with our local one
        // Note: This requires modifying Application to accept external TileManager
        // For now, this is a demonstration of how to set it up

        logger->info("=== Starting Application with Local Tiles ===");
        logger->info("Controls:");
        logger->info("  Mouse drag: Rotate globe");
        logger->info("  Mouse wheel: Zoom");
        logger->info("  Keys 1-9: Jump to zoom level");
        logger->info("  ESC: Exit");

        return app.run();

    }
    catch (const std::exception& e)
    {
        std::cerr << "Fatal error: " << e.what() << std::endl;
        return 1;
    }
    catch (...)
    {
        std::cerr << "Unknown fatal error occurred" << std::endl;
        return 1;
    }
}
