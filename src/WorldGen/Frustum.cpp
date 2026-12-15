#include "Frustum.h"

#include "World.h"

bool Frustum::isChunkInFrustum(const glm::vec3& minCorner, const glm::vec3& maxCorner, const FrustumPlanes& frustum) {
    // Plane normals point inwards: the box is outside if even its corner furthest along
    // the normal lies behind the plane.
    for (const Plane* plane : {&frustum.nearFace, &frustum.leftFace, &frustum.rightFace,
                               &frustum.topFace, &frustum.bottomFace, &frustum.farFace}) {
        const glm::vec3 corner(plane->normal.x > 0.0f ? maxCorner.x : minCorner.x,
                               plane->normal.y > 0.0f ? maxCorner.y : minCorner.y,
                               plane->normal.z > 0.0f ? maxCorner.z : minCorner.z);
        if (plane->getSignedDistanceToPlane(corner) < 0.0f) return false;
    }
    return true;
}

Frustum::FrustumPlanes Frustum::createFrustumFromCamera(const Camera& cam, float aspect, float fovYDegrees,
                                                                float zNear, float zFar)
{
    FrustumPlanes     frustum;
    const float halfVSide = zFar * tanf(glm::radians(fovYDegrees) * .5f);
    const float halfHSide = halfVSide * aspect;
    const glm::vec3 frontMultFar = zFar * cam.Front;
    // Same basis as glm::lookAt in Camera::GetViewMatrix.
    const glm::vec3 right = glm::normalize(glm::cross(cam.Front, cam.Up));
    const glm::vec3 up = glm::cross(right, cam.Front);

    frustum.nearFace = { cam.position + zNear * cam.Front, cam.Front };
    frustum.farFace = { cam.position + frontMultFar, -cam.Front };
    frustum.rightFace = { cam.position,
                            glm::cross(frontMultFar - right * halfHSide, up) };
    frustum.leftFace = { cam.position,
                            glm::cross(up,frontMultFar + right * halfHSide) };
    frustum.topFace = { cam.position,
                            glm::cross(right, frontMultFar - up * halfVSide) };
    frustum.bottomFace = { cam.position,
                            glm::cross(frontMultFar + up * halfVSide, right) };

    return frustum;
}