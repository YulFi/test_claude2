#include "Frustum.h"

float Plane::distanceToPoint(const glm::vec3& point) const {
    return glm::dot(normal, point) + distance;
}

void Frustum::extract(const glm::mat4& viewProj) {
    // Left plane
    planes[0].normal = glm::vec3(viewProj[0][3] + viewProj[0][0],
                                 viewProj[1][3] + viewProj[1][0],
                                 viewProj[2][3] + viewProj[2][0]);
    planes[0].distance = viewProj[3][3] + viewProj[3][0];
    
    // Right plane
    planes[1].normal = glm::vec3(viewProj[0][3] - viewProj[0][0],
                                 viewProj[1][3] - viewProj[1][0],
                                 viewProj[2][3] - viewProj[2][0]);
    planes[1].distance = viewProj[3][3] - viewProj[3][0];
    
    // Bottom plane
    planes[2].normal = glm::vec3(viewProj[0][3] + viewProj[0][1],
                                 viewProj[1][3] + viewProj[1][1],
                                 viewProj[2][3] + viewProj[2][1]);
    planes[2].distance = viewProj[3][3] + viewProj[3][1];
    
    // Top plane
    planes[3].normal = glm::vec3(viewProj[0][3] - viewProj[0][1],
                                 viewProj[1][3] - viewProj[1][1],
                                 viewProj[2][3] - viewProj[2][1]);
    planes[3].distance = viewProj[3][3] - viewProj[3][1];
    
    // Near plane
    planes[4].normal = glm::vec3(viewProj[0][3] + viewProj[0][2],
                                 viewProj[1][3] + viewProj[1][2],
                                 viewProj[2][3] + viewProj[2][2]);
    planes[4].distance = viewProj[3][3] + viewProj[3][2];
    
    // Far plane
    planes[5].normal = glm::vec3(viewProj[0][3] - viewProj[0][2],
                                 viewProj[1][3] - viewProj[1][2],
                                 viewProj[2][3] - viewProj[2][2]);
    planes[5].distance = viewProj[3][3] - viewProj[3][2];
    
    // Normalize all planes
    for (int i = 0; i < 6; i++) {
        float length = glm::length(planes[i].normal);
        planes[i].normal /= length;
        planes[i].distance /= length;
    }
}

bool Frustum::sphereInFrustum(const glm::vec3& center, float radius) const {
    for (int i = 0; i < 6; i++) {
        if (planes[i].distanceToPoint(center) < -radius) {
            return false;
        }
    }
    return true;
}