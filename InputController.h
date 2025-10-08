#pragma once

#include <GLFW/glfw3.h>
#include "Camera.h"
#include "ILogger.h"
#include <glm/glm.hpp>
#include <memory>

namespace globe {

class InputController {
private:
    Camera& camera_;
    std::shared_ptr<ILogger> logger_;
    GLFWwindow* window_;
    
    int windowWidth_;
    int windowHeight_;
    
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
    
public:
    InputController(Camera& camera, GLFWwindow* window, 
                   int windowWidth, int windowHeight,
                   std::shared_ptr<ILogger> logger = nullptr)
        : camera_(camera)
        , logger_(std::move(logger))
        , window_(window)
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
        view = view * glm::mat4_cast(camera_.getDragStartRotation());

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
        camera_.zoom(static_cast<float>(yoffset));
        
        if (logger_) {
            logger_->debug("Zoom: distance = " + 
                         std::to_string((int)camera_.getDistance()));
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