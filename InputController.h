#pragma once

#include <GLFW/glfw3.h>
#include "Camera.h"
#include "ILogger.h"
#include "LODCalculator.h"
#include <glm/glm.hpp>
#include <memory>
#include <cmath>

namespace globe {

class InputController {
private:
    Camera& camera_;
    std::shared_ptr<ILogger> logger_;
    GLFWwindow* window_;
    LODCalculator* lodCalculator_;  // For calculating target zoom distances

    int windowWidth_;
    int windowHeight_;
    int currentTargetZoom_ = -1;  // Track current intended zoom level
    
    // Ray casting for sphere intersection
    static bool intersectSphere(const glm::vec3& origin, const glm::vec3& dir, 
                               float radius, glm::vec3& hit) {
        float a = glm::dot(dir, dir);
        float b = 2.0f * glm::dot(origin, dir);
        float c = glm::dot(origin, origin) - radius * radius;
        float disc = b * b - 4.0f * a * c;
        
        if (disc < 0.0f) return false;
        
        float t = (-b - sqrt(disc)) / (2.0f * a);
        if (t < 0.0f) t = (-b + sqrt(disc)) / (2.0f * a);
        if (t < 0.0f) return false;
        
        hit = origin + t * dir;
        return true;
    }
    
    glm::vec3 getRay(double mouseX, double mouseY) const {
        float x = (2.0f * mouseX) / windowWidth_ - 1.0f;
        float y = 1.0f - (2.0f * mouseY) / windowHeight_;
        
        glm::mat4 view = camera_.getViewMatrix();
        glm::mat4 proj = glm::perspective(
            glm::radians(45.0f),
            static_cast<float>(windowWidth_) / windowHeight_,
            10.0f, 100000.0f
        );
        
        glm::vec4 rayClip(x, y, -1.0f, 1.0f);
        glm::vec4 rayEye = glm::inverse(proj) * rayClip;
        rayEye = glm::vec4(rayEye.x, rayEye.y, -1.0f, 0.0f);
        glm::vec3 rayWorld = glm::vec3(glm::inverse(view) * rayEye);
        
        return glm::normalize(rayWorld);
    }
    
    // Calculate target distance for a zoom level to get 1:1 pixel mapping
    float getDistanceForZoomLevel(int zoomLevel, float fovDegrees, int screenHeight) const {
        if (!lodCalculator_) return 10000.0f;

        // We want: tile pixel size = screen pixel size
        // Screen pixel size (km) = viewportHeight / screenHeight
        // viewportHeight = 2 * distance * tan(fov/2)
        // Tile pixel size = (earthCircumference / 2^zoom) / 256

        const float earthRadiusKm = 6371.0f;
        const float earthCircumference = 2.0f * M_PI * earthRadiusKm;
        const float tileSize = 256.0f;

        // Tile pixel size at this zoom
        float tilesAtZoom = std::pow(2.0f, zoomLevel);
        float tilePixelSizeKm = (earthCircumference / tilesAtZoom) / tileSize;

        // Solve for distance: tilePixelSizeKm = (2 * distance * tan(fov/2)) / screenHeight
        float fovRadians = glm::radians(fovDegrees);
        float distance = (tilePixelSizeKm * screenHeight) / (2.0f * std::tan(fovRadians / 2.0f));

        // Add earth radius back (distance is from center, not surface)
        return distance + earthRadiusKm;
    }

public:
    InputController(Camera& camera, GLFWwindow* window,
                   int windowWidth, int windowHeight,
                   LODCalculator* lodCalculator = nullptr,
                   std::shared_ptr<ILogger> logger = nullptr)
        : camera_(camera)
        , logger_(std::move(logger))
        , window_(window)
        , lodCalculator_(lodCalculator)
        , windowWidth_(windowWidth)
        , windowHeight_(windowHeight)
    {}
    
    void onMouseButton(int button, int action, int mods) {
        if (button == GLFW_MOUSE_BUTTON_LEFT) {
            if (action == GLFW_PRESS) {
                double mx, my;
                glfwGetCursorPos(window_, &mx, &my);

                glm::vec3 camPos = camera_.getPosition();
                glm::vec3 rayDir = getRay(mx, my);

                glm::vec3 hitPoint;
                if (intersectSphere(camPos, rayDir, 6371.0f, hitPoint)) {
                    camera_.startDrag(hitPoint);

                    if (logger_) {
                        logger_->debug("Started drag");
                    }
                }
            } else if (action == GLFW_RELEASE) {
                camera_.endDrag();

                if (logger_) {
                    logger_->debug("Ended drag");
                }
            }
        }
    }
    
    void onCursorPos(double xpos, double ypos) {
        if (!camera_.isDragging()) return;

        // Calculate ray using drag start rotation (not current rotation)
        glm::mat4 view = glm::translate(glm::mat4(1.0f),
            glm::vec3(0.0f, 0.0f, -camera_.getDistance()));
        view = glm::rotate(view, camera_.getDragStartLatitude(), glm::vec3(1.0f, 0.0f, 0.0f));
        view = glm::rotate(view, camera_.getDragStartLongitude(), glm::vec3(0.0f, 1.0f, 0.0f));

        glm::mat4 proj = glm::perspective(
            glm::radians(45.0f),
            static_cast<float>(windowWidth_) / windowHeight_,
            10.0f, 100000.0f
        );

        // Convert mouse to NDC
        float x = (2.0f * xpos) / windowWidth_ - 1.0f;
        float y = 1.0f - (2.0f * ypos) / windowHeight_;

        // Calculate ray direction in world space using drag start view
        glm::vec4 rayClip(x, y, -1.0f, 1.0f);
        glm::vec4 rayEye = glm::inverse(proj) * rayClip;
        rayEye = glm::vec4(rayEye.x, rayEye.y, -1.0f, 0.0f);
        glm::vec3 rayWorld = glm::vec3(glm::inverse(view) * rayEye);
        rayWorld = glm::normalize(rayWorld);

        glm::vec3 camPos = glm::vec3(glm::inverse(view) * glm::vec4(0, 0, 0, 1));

        glm::vec3 currentPoint;
		if (intersectSphere(camPos, rayWorld, 6371.0f, currentPoint)) {
			camera_.updateDrag(currentPoint);
		}
    }
    
    void onScroll(double xoffset, double yoffset) {
        // Get cursor position
        double mouseX, mouseY;
        glfwGetCursorPos(window_, &mouseX, &mouseY);

        // Calculate normalized cursor position (-1 to 1)
        float cursorX = (2.0f * mouseX) / windowWidth_ - 1.0f;
        float cursorY = 1.0f - (2.0f * mouseY) / windowHeight_;

        // Get point under cursor before zoom
        glm::vec3 camPos = camera_.getPosition();
        glm::vec3 rayDir = getRay(mouseX, mouseY);

        glm::vec3 hitPoint;
        bool hasTarget = intersectSphere(camPos, rayDir, 6371.0f, hitPoint);

        float targetLon = 0.0f, targetLat = 0.0f;
        if (hasTarget) {
            // Convert hit point to lat/lon
            glm::vec3 normalized = glm::normalize(hitPoint);
            targetLon = atan2(normalized.x, normalized.z);
            targetLat = asin(glm::clamp(normalized.y, -1.0f, 1.0f));
        }

        // Store camera state before zoom
        float oldLon = camera_.getLongitude();
        float oldLat = camera_.getLatitude();

        // Pre-calculated distances for 1:1 pixel mapping at 1080p, 45° FOV
        // Formula: distance = (earthCircumference / 2^zoom / 256) * screenHeight / (2 * tan(fov/2)) + earthRadius
        // Earth circumference = 40,075 km, radius = 6,371 km
        // For 1080p and 45° FOV: distance = (156.543 / 2^zoom) * 1080 / 0.8284 + 6371
        static const float zoomDistances[] = {
            40000.0f,  // Zoom 1:  tile is huge, very far
            26400.0f,  // Zoom 2:
            16571.0f,  // Zoom 3:
            10657.0f,  // Zoom 4:
            7700.0f,   // Zoom 5:
            7221.0f,   // Zoom 6:
            6896.0f,   // Zoom 7:
            6634.0f,   // Zoom 8:
            6503.0f,   // Zoom 9:
            6437.0f,   // Zoom 10:
            6404.0f,   // Zoom 11:
            6387.5f,   // Zoom 12: getting very close now
            6379.3f,   // Zoom 13:
            6375.1f,   // Zoom 14:
            6373.1f,   // Zoom 15:
            6372.0f,   // Zoom 16: almost at surface
            6371.5f,   // Zoom 17:
            6371.3f,   // Zoom 18:
            6371.1f,   // Zoom 19:
            6371.05f   // Zoom 20: nearly touching surface (50m above)
        };
        const int maxZoom = 20;
        const int minZoom = 1;

        // Find current zoom level based on distance
        float currentDistance = camera_.getDistance();
        int currentZoom = minZoom;

        for (int z = minZoom; z <= maxZoom; ++z) {
            if (currentDistance >= zoomDistances[z - 1]) {
                currentZoom = z;
                break;
            }
        }

        // Initialize target zoom if first time
        if (currentTargetZoom_ < 0) {
            currentTargetZoom_ = currentZoom;
        }

        // Step up or down one zoom level
        if (yoffset > 0) {
            currentTargetZoom_ = std::min(currentTargetZoom_ + 1, maxZoom);
        } else if (yoffset < 0) {
            currentTargetZoom_ = std::max(currentTargetZoom_ - 1, minZoom);
        }

        // Set exact distance for this zoom level
        float targetDistance = zoomDistances[currentTargetZoom_ - 1];
        camera_.setDistance(targetDistance);

        // Adjust camera rotation to keep target point under cursor
        if (hasTarget) {
            // Calculate the field of view angle for the cursor position
            float fov = glm::radians(45.0f);
            float aspect = static_cast<float>(windowWidth_) / windowHeight_;

            // Convert cursor position to angular offsets
            float cursorAngleX = cursorX * glm::tan(fov * 0.5f) * aspect;
            float cursorAngleY = cursorY * glm::tan(fov * 0.5f);

            // New camera position: adjust from target based on cursor offset
            // Using same sign convention as drag (which works correctly)
            float newLon = targetLon + cursorAngleX;
            float newLat = targetLat + cursorAngleY;

            camera_.setRotation(newLon, newLat);
        }

        if (logger_) {
            logger_->info("Zoom level: " + std::to_string(currentTargetZoom_) +
                         " (distance: " + std::to_string((int)targetDistance) + " km)");
        }
    }
    
    void onKey(int key, int scancode, int action, int mods) {
        if (action != GLFW_PRESS) return;

        // Number keys 1-9 for quick zoom
        if (key >= GLFW_KEY_1 && key <= GLFW_KEY_9) {
            int targetZoom = key - GLFW_KEY_1 + 1;

            float distances[] = {40000.0f, 25000.0f, 15000.0f, 10000.0f,
                               8000.0f, 7200.0f, 6800.0f, 6500.0f, 6300.0f};

            if (targetZoom >= 1 && targetZoom <= 9) {
                camera_.setDistance(distances[targetZoom - 1]);

                if (logger_) {
                    logger_->info("Quick zoom to level " + std::to_string(targetZoom) +
                                 " (distance: " + std::to_string((int)distances[targetZoom-1]) + " km)");
                }
            }
        }

        // ESC to exit
        if (key == GLFW_KEY_ESCAPE) {
            glfwSetWindowShouldClose(window_, GLFW_TRUE);
        }
    }
    
    void updateWindowSize(int width, int height) {
        windowWidth_ = width;
        windowHeight_ = height;
    }
};

} // namespace globe