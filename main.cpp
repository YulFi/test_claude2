//#include "Application.h"
//#include "Configuration.h"
//#include "ILogger.h"
//#include <iostream>
//#include <memory>
//
//using namespace globe;
//
//int main(int argc, char** argv) {
//    try
//    {
//        // Create logger
//        auto logger = std::make_shared<ConsoleLogger>();
//        logger->setLevel(LogLevel::Info);
//
//        // Create configuration
//        Configuration config;
//
//        // Configure rendering
//        RenderConfig renderConfig;
//        renderConfig.windowWidth = 1920;
//        renderConfig.windowHeight = 1080;
//        renderConfig.msaaSamples = 4;
//        renderConfig.fieldOfView = 45.0f;
//        renderConfig.nearPlane = 10.0f;
//        renderConfig.farPlane = 100000.0f;
//        renderConfig.enableVSync = true;
//        renderConfig.enableFrustumCulling = true;
//        config.setRender(renderConfig);
//
//        // Configure tiles
//        TileConfig tileConfig;
//        tileConfig.serverUrl = "https://tile.openstreetmap.org/{z}/{x}/{y}.png";
//        tileConfig.capabilitiesUrl = "https://osmlab.github.io/wmts-osm/WMTSCapabilities.xml";
//        tileConfig.userAgent = "WMTS-Globe-Renderer-Production/2.0";
//        tileConfig.tileSize = 256;
//        tileConfig.minZoomLevel = 1;
//        tileConfig.maxZoomLevel = 18;  // OpenStreetMap goes up to 19, we set 18 as default
//        tileConfig.tilesPerFrame = 10;
//        tileConfig.downloadThreads = 8;
//        tileConfig.downloadTimeoutSeconds = 10;
//        config.setTile(tileConfig);
//
//        // Auto-detect max zoom level from WMTS server
//        logger->info("Auto-detecting maximum zoom level...");
//        if (config.autoDetectMaxZoom(logger)) {
//            int detectedZoom = config.tile().maxZoomLevel;
//            logger->info("Successfully auto-detected max zoom level: " + std::to_string(detectedZoom));
//
//            // Cap to reasonable level for OpenStreetMap (tiles may not exist everywhere at high zoom)
//            const int reasonableMaxZoom = 19;  // OSM max is 19
//            if (detectedZoom > reasonableMaxZoom) {
//                logger->warning("Detected zoom " + std::to_string(detectedZoom) +
//                               " is high. Capping to " + std::to_string(reasonableMaxZoom) +
//                               " (OpenStreetMap maximum)");
//                TileConfig updatedConfig = config.tile();
//                updatedConfig.maxZoomLevel = reasonableMaxZoom;
//                config.setTile(updatedConfig);
//            }
//        } else {
//            logger->warning("Failed to auto-detect, using configured max zoom level: " +
//                            std::to_string(config.tile().maxZoomLevel));
//        }
//
//        // Configure caching
//        CacheConfig cacheConfig;
//        cacheConfig.directory = "./tile_cache";
//        cacheConfig.maxMemoryCacheSizeMB = 512;
//        cacheConfig.maxDiskCacheSizeMB = 2048;
//        cacheConfig.enableDiskCache = true;
//        cacheConfig.enableMemoryCache = true;
//        config.setCache(cacheConfig);
//
//        // Configure mesh
//        MeshConfig meshConfig;
//        meshConfig.subdivisions = 16;  // 16x16 = 256 vertices per tile (was 64x64 = 4096!)
//        meshConfig.earthRadiusKm = 6371.0;
//        config.setMesh(meshConfig);
//
//        // Configure camera
//        CameraConfig cameraConfig;
//        cameraConfig.initialDistance = 15000.0f;
//        cameraConfig.minDistance = 500.0f;
//        cameraConfig.maxDistance = 50000.0f;
//        cameraConfig.zoomSpeed = 1.0f;
//        cameraConfig.rotationSensitivity = 1.0f;
//        config.setCamera(cameraConfig);
//
//        // Validate configuration
//        std::string validationError;
//        if (!config.validate(validationError))
//        {
//            logger->critical("Configuration validation failed: " + validationError);
//            return 1;
//        }
//
//        logger->info("Configuration validated successfully");
//
//        // Create and run application
//        Application app(config);
//        app.setLogger(logger);
//
//        return app.run();
//
//    }
//    catch (const std::exception& e)
//    {
//        std::cerr << "Fatal error: " << e.what() << std::endl;
//        return 1;
//    }
//    catch (...)
//    {
//        std::cerr << "Unknown fatal error occurred" << std::endl;
//        return 1;
//    }
//}