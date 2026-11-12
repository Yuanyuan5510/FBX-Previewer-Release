#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

// Turntable-style orbit camera around a target point (Y is up).
struct OrbitCamera {
    glm::vec3 target{0.0f};
    float distance = 5.0f;
    float yaw = glm::radians(35.0f);   // around Y
    float pitch = glm::radians(20.0f); // above the horizon
    float fovY = glm::radians(45.0f);
    float sceneRadius = 1.0f;          // used for clip planes and zoom limits

    glm::vec3 forwardToEye() const {
        return {std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw)};
    }
    glm::vec3 eye() const { return target + distance * forwardToEye(); }

    glm::mat4 view() const { return glm::lookAt(eye(), target, glm::vec3(0, 1, 0)); }

    glm::mat4 projection(float aspect) const {
        float nearPlane = std::max(distance * 0.01f, sceneRadius * 1e-4f);
        float farPlane = distance * 10.0f + sceneRadius * 10.0f;
        return glm::perspective(fovY, aspect, nearPlane, farPlane);
    }

    void orbit(float dxPixels, float dyPixels) {
        const float speed = 0.006f;
        yaw -= dxPixels * speed;
        pitch += dyPixels * speed;
        const float limit = glm::radians(89.0f);
        pitch = std::clamp(pitch, -limit, limit);
    }

    // Moves the target in the view plane so the model follows the cursor.
    void pan(float dxPixels, float dyPixels, float viewportHeight) {
        float worldPerPixel = 2.0f * distance * std::tan(fovY * 0.5f) / std::max(viewportHeight, 1.0f);
        glm::vec3 back = forwardToEye();
        glm::vec3 right = glm::normalize(glm::cross(glm::vec3(0, 1, 0), back));
        glm::vec3 up = glm::cross(back, right);
        target += (-dxPixels * right + dyPixels * up) * worldPerPixel;
    }

    void zoom(float wheelSteps) {
        distance *= std::pow(0.88f, wheelSteps);
        distance = std::clamp(distance, sceneRadius * 0.01f, sceneRadius * 100.0f);
    }

    // Centers the camera on a bounding sphere, keeping the current angles.
    void frame(const glm::vec3& center, float radius) {
        sceneRadius = std::max(radius, 1e-6f);
        target = center;
        distance = sceneRadius / std::sin(fovY * 0.5f) * 1.1f;
    }

    void resetAngles() {
        yaw = glm::radians(35.0f);
        pitch = glm::radians(20.0f);
    }
};
