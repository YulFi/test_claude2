#pragma once

#include <GLFW/glfw3.h>
#include "Camera.h"
#include "ILogger.h"
#include <glm/glm.hpp>
#include <memory>

namespace globe
{

class InputHandler
{
private:
    Camera& camera_;
    std::shared_ptr<ILogger> logger_;
    GLFWwindow* window_;

    int windowWidth_;
    int windowHeight_;

    // Ray casting for sphere intersection
    static bool intersectSphere(const glm::vec3& origin, const glm::vec3& dir,
                                float radius, glm::vec3& hit);

    glm::vec3 getRay(double mouseX, double mouseY) const;

public:
    InputHandler(Camera& camera, GLFWwindow* window,
                 int windowWidth, int windowHeight,
                 std::shared_ptr<ILogger> logger = nullptr);

    // GLFW callback handlers
    void onMouseButton(int button, int action, int mods);
    void onCursorPos(double xpos, double ypos);
    void onScroll(double xoffset, double yoffset);
    void onKey(int key, int scancode, int action, int mods);

    // Update window size when it changes
    void updateWindowSize(int width, int height);
};

} // namespace globe