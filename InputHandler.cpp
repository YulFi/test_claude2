#include "InputHandler.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cmath>

namespace globe
{

InputHandler::InputHandler(Camera& camera, GLFWwindow* window,
                           int windowWidth, int windowHeight,
                           std::shared_ptr<ILogger> logger)
    : camera_(camera)
    , logger_(std::move(logger))
    , window_(window)
    , windowWidth_(windowWidth)
    , windowHeight_(windowHeight)
{
}

bool InputHandler::intersectSphere(const glm::vec3& origin, const glm::vec3& dir,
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

glm::vec3 InputHandler::getRay(double mouseX, double mouseY) const {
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

void InputHandler::onMouseButton(int button, int action, int mods) {
    if (button == GLFW_MOUSE_BUTTON_LEFT)
    {
        if (action == GLFW_PRESS)
        {
            double mx, my;
            glfwGetCursorPos(window_, &mx, &my);

            glm::vec3 camPos = camera_.getPosition();
            glm::vec3 rayDir = getRay(mx, my);

            glm::vec3 hitPoint;
            if (intersectSphere(camPos, rayDir, 6371.0f, hitPoint))
            {
                camera_.startDrag(hitPoint);

                if (logger_)
                {
                    logger_->debug("Started drag");
                }
            }
        }
        else if (action == GLFW_RELEASE)
        {
            camera_.endDrag();

            if (logger_)
            {
                logger_->debug("Ended drag");
            }
        }
    }
}

void InputHandler::onCursorPos(double xpos, double ypos) {
    if (!camera_.isDragging()) return;

    // Use original rotation for ray casting
    glm::mat4 view = glm::translate(glm::mat4(1.0f),
                                    glm::vec3(0.0f, 0.0f, -camera_.getDistance()));
    view = glm::rotate(view, camera_.getDragStartLatitude(), glm::vec3(1.0f, 0.0f, 0.0f));
    view = glm::rotate(view, camera_.getDragStartLongitude(), glm::vec3(0.0f, 1.0f, 0.0f));

    glm::vec3 camPos = glm::vec3(glm::inverse(view) * glm::vec4(0, 0, 0, 1));
    glm::vec3 rayDir = getRay(xpos, ypos);

    glm::vec3 currentPoint;
    if (intersectSphere(camPos, rayDir, 6371.0f, currentPoint))
    {
        camera_.updateDrag(currentPoint);
    }
}

void InputHandler::onScroll(double xoffset, double yoffset) {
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

    // Perform zoom
    camera_.zoom(static_cast<float>(yoffset));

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

    if (logger_)
    {
        logger_->debug("Zoom: distance = " +
                       std::to_string((int)camera_.getDistance()));
    }
}

void InputHandler::onKey(int key, int scancode, int action, int mods) {
    if (action != GLFW_PRESS) return;

    // Number keys 1-9 for quick zoom
    if (key >= GLFW_KEY_1 && key <= GLFW_KEY_9)
    {
        int targetZoom = key - GLFW_KEY_1 + 1;

        float distances[] = { 40000.0f, 25000.0f, 15000.0f, 10000.0f,
                           8000.0f, 7200.0f, 6800.0f, 6500.0f, 6300.0f };

        if (targetZoom >= 1 && targetZoom <= 9)
        {
            camera_.setDistance(distances[targetZoom - 1]);

            if (logger_)
            {
                logger_->info("Quick zoom to level " + std::to_string(targetZoom) +
                              " (distance: " + std::to_string((int)distances[targetZoom - 1]) + " km)");
            }
        }
    }

    // ESC to exit
    if (key == GLFW_KEY_ESCAPE)
    {
        glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }
}

void InputHandler::updateWindowSize(int width, int height) {
    windowWidth_ = width;
    windowHeight_ = height;
}

} // namespace globe