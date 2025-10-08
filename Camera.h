#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace globe
{

class Camera
{
private:
    glm::quat rotation_;
    float distance_;
    float minDistance_;
    float maxDistance_;
    float zoomSpeed_;

    // For drag operations
    glm::vec3 dragStartPoint_;
    glm::quat dragStartRotation_;
    bool isDragging_ = false;

public:
    Camera(float initialDistance, float minDist, float maxDist, float zoomSpeed = 1.0f)
        : rotation_(1.0f, 0.0f, 0.0f, 0.0f)
        , distance_(initialDistance)
        , minDistance_(minDist)
        , maxDistance_(maxDist)
        , zoomSpeed_(zoomSpeed)
    {
    }

    // Camera transformations
    glm::mat4 getViewMatrix() const {
        glm::mat4 view = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -distance_));
        view = view * glm::mat4_cast(rotation_);
        return view;
    }

    glm::vec3 getPosition() const {
        glm::mat4 view = getViewMatrix();
        glm::vec4 pos = glm::inverse(view) * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        return glm::vec3(pos);
    }

    glm::quat getRotation() const { return rotation_; }
    float getDistance() const { return distance_; }

    // Simple zoom
    void zoom(float delta) {
        float speed = calculateZoomSpeed();
        distance_ -= delta * speed;
        distance_ = glm::clamp(distance_, minDistance_, maxDistance_);
    }

    // Rotation
    void rotate(const glm::quat& deltaRotation) {
        rotation_ = rotation_ * deltaRotation;
        rotation_ = glm::normalize(rotation_);
    }

    void setRotation(const glm::quat& rotation) {
        rotation_ = glm::normalize(rotation);
    }

    // Simple drag operations
    void startDrag(const glm::vec3& surfacePoint) {
        isDragging_ = true;
        dragStartPoint_ = surfacePoint;
        dragStartRotation_ = rotation_;
    }

    void updateDrag(const glm::vec3& currentPoint) {
        if (!isDragging_) return;

        glm::quat deltaRotation = rotationBetweenVectors(dragStartPoint_, currentPoint);
        rotation_ = dragStartRotation_ * deltaRotation;
        rotation_ = glm::normalize(rotation_);
    }

    void endDrag() {
        isDragging_ = false;
    }

    bool isDragging() const { return isDragging_; }

    glm::quat getDragStartRotation() const { return dragStartRotation_; }

    // Configuration
    void setZoomSpeed(float speed) { zoomSpeed_ = speed; }
    void setDistance(float distance) {
        distance_ = glm::clamp(distance, minDistance_, maxDistance_);
    }
    void setDistanceLimits(float minDist, float maxDist) {
        minDistance_ = minDist;
        maxDistance_ = maxDist;
        distance_ = glm::clamp(distance_, minDistance_, maxDistance_);
    }

private:
    float calculateZoomSpeed() const {
        // Variable zoom speed based on distance
        if (distance_ < 1000.0f) return 50.0f * zoomSpeed_;
        if (distance_ < 5000.0f) return 100.0f * zoomSpeed_;
        if (distance_ < 10000.0f) return 200.0f * zoomSpeed_;
        return 500.0f * zoomSpeed_;
    }

    static glm::quat rotationBetweenVectors(const glm::vec3& start, const glm::vec3& dest) {
        glm::vec3 v1 = glm::normalize(start);
        glm::vec3 v2 = glm::normalize(dest);

        float cosTheta = glm::dot(v1, v2);
        glm::vec3 rotationAxis;

        if (cosTheta < -0.9999f)
        {
            rotationAxis = glm::cross(glm::vec3(0.0f, 0.0f, 1.0f), v1);
            if (glm::length(rotationAxis) < 0.01f)
                rotationAxis = glm::cross(glm::vec3(1.0f, 0.0f, 0.0f), v1);
            rotationAxis = glm::normalize(rotationAxis);
            return glm::angleAxis(glm::radians(180.0f), rotationAxis);
        }

        rotationAxis = glm::cross(v1, v2);
        float s = sqrt((1.0f + cosTheta) * 2.0f);
        float invs = 1.0f / s;

        return glm::quat(s * 0.5f, rotationAxis.x * invs,
                         rotationAxis.y * invs, rotationAxis.z * invs);
    }
};

} // namespace globe
