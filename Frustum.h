#pragma once

#include <glm/glm.hpp>

struct Plane {
    glm::vec3 normal;
    float distance;
    
    float distanceToPoint(const glm::vec3& point) const;
};

class Frustum {
public:
    Plane planes[6];
    
    void extract(const glm::mat4& viewProj);
    bool sphereInFrustum(const glm::vec3& center, float radius) const;
};