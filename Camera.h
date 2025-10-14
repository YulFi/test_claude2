#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace globe
{

class Camera
{
private:
    // Constrained rotation: longitude (around Y axis) and latitude (around X axis)
    float longitude_;  // Rotation around Y axis (left-right)
    float latitude_;   // Rotation around X axis (up-down)

    float distance_;
    float minDistance_;
    float maxDistance_;
    float zoomSpeed_;

    // For drag operations
    glm::vec3 dragStartPoint_;
    float dragStartLongitude_;
    float dragStartLatitude_;
    bool isDragging_ = false;

public:
    Camera(float initialDistance, float minDist, float maxDist, float zoomSpeed = 1.0f)
        : longitude_(0.0f)
        , latitude_(0.0f)
        , distance_(initialDistance)
        , minDistance_(minDist)
        , maxDistance_(maxDist)
        , zoomSpeed_(zoomSpeed)
    {
    }

    // Camera transformations
    glm::mat4 getViewMatrix() const {
        glm::mat4 view = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -distance_));
        // Apply latitude rotation (around X axis) first, then longitude (around Y axis)
        // This keeps north locked upwards
        view = glm::rotate(view, latitude_, glm::vec3(1.0f, 0.0f, 0.0f));
        view = glm::rotate(view, longitude_, glm::vec3(0.0f, 1.0f, 0.0f));
        return view;
    }

    glm::vec3 getPosition() const {
        glm::mat4 view = getViewMatrix();
        glm::vec4 pos = glm::inverse(view) * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        return glm::vec3(pos);
    }

    glm::quat getRotation() const {
        // Construct quaternion from longitude and latitude for compatibility
        glm::quat latRot = glm::angleAxis(latitude_, glm::vec3(1.0f, 0.0f, 0.0f));
        glm::quat lonRot = glm::angleAxis(longitude_, glm::vec3(0.0f, 1.0f, 0.0f));
        return latRot * lonRot;
    }
    float getDistance() const { return distance_; }
    float getLongitude() const { return longitude_; }
    float getLatitude() const { return latitude_; }

    // Simple zoom
    void zoom(float delta) {
        float speed = calculateZoomSpeed();
        distance_ -= delta * speed;
        distance_ = glm::clamp(distance_, minDistance_, maxDistance_);
    }

    // Rotation
    void rotate(float deltaLongitude, float deltaLatitude) {
        longitude_ += deltaLongitude;
        latitude_ += deltaLatitude;

        // Clamp latitude to prevent flipping over the poles
        latitude_ = glm::clamp(latitude_, -glm::half_pi<float>() * 0.99f, glm::half_pi<float>() * 0.99f);

        // Normalize longitude to [-PI, PI]
        while (longitude_ > glm::pi<float>()) longitude_ -= glm::two_pi<float>();
        while (longitude_ < -glm::pi<float>()) longitude_ += glm::two_pi<float>();
    }

    void setRotation(float longitude, float latitude) {
        longitude_ = longitude;
        latitude_ = glm::clamp(latitude, -glm::half_pi<float>() * 0.99f, glm::half_pi<float>() * 0.99f);

        // Normalize longitude to [-PI, PI]
        while (longitude_ > glm::pi<float>()) longitude_ -= glm::two_pi<float>();
        while (longitude_ < -glm::pi<float>()) longitude_ += glm::two_pi<float>();
    }

    // Simple drag operations
    void startDrag(const glm::vec3& surfacePoint) {
        isDragging_ = true;
        dragStartPoint_ = surfacePoint;
        dragStartLongitude_ = longitude_;
        dragStartLatitude_ = latitude_;
    }

    void updateDrag(const glm::vec3& currentPoint) {
        if (!isDragging_) return;

        // Convert start and current points to spherical coordinates
        glm::vec3 start = glm::normalize(dragStartPoint_);
        glm::vec3 current = glm::normalize(currentPoint);

        // Calculate the difference in longitude and latitude
        float startLon = atan2(start.x, start.z);
        float startLat = asin(start.y);

        float currentLon = atan2(current.x, current.z);
        float currentLat = asin(current.y);

        // Calculate deltas and apply to the drag start rotation
        float deltaLon = currentLon - startLon;
        float deltaLat = currentLat - startLat;

        // Flip the longitude sign to match intuitive drag behavior
        longitude_ = dragStartLongitude_ + deltaLon;
        latitude_ = dragStartLatitude_ - deltaLat;

        // Clamp latitude to prevent flipping over poles
        latitude_ = glm::clamp(latitude_, -glm::half_pi<float>() * 0.99f, glm::half_pi<float>() * 0.99f);

        // Normalize longitude
        while (longitude_ > glm::pi<float>()) longitude_ -= glm::two_pi<float>();
        while (longitude_ < -glm::pi<float>()) longitude_ += glm::two_pi<float>();
    }

    void endDrag() {
        isDragging_ = false;
    }

    bool isDragging() const { return isDragging_; }

    float getDragStartLongitude() const { return dragStartLongitude_; }
    float getDragStartLatitude() const { return dragStartLatitude_; }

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
};

} // namespace globe
