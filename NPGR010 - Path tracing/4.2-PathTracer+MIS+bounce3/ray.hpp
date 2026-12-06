#pragma once

#include "math.hpp"

//////////////////////////////////////////////////////////////////////////
// cast Ray
struct Ray {
    Ray() = default;

    Ray(const Vec3f &aOrg, const Vec3f &aDir, float aTMin)
        : origin(aOrg), direction(aDir), offset(aTMin) {
    }

    Vec3f origin; //!< Ray origin
    Vec3f direction; //!< Ray direction
    float offset{}; //!< Minimal distance to intersection
};

struct Intersection {
    Intersection() = default;

    explicit Intersection(float aMaxDist)
        : distance(aMaxDist) {
    }

    float distance{}; //!< Distance to the closest intersection (serves as ray.tmax)
    int materialID{}; //!< ID of intersected material
    int lightID{}; //!< ID of intersected light (if < 0, then none)
    Vec3f normal; //!< Normal vector at the intersection
};

struct ShadingPoint {
    ShadingPoint(const Ray &ray, const Intersection &hit) {
        frame.SetFromZ(hit.normal);
        worldPosition = ray.origin + ray.direction * hit.distance;
        directionFromPoint = frame.ToLocal(-ray.direction);
    }

    CoordinateFrame frame{}; // local coordinate system
    Vec3f worldPosition{}; // pos in world coordinates
    Vec3f directionFromPoint{}; // direction from pos on the surface to camera / prev pos in Local frame
};

struct BrdfSample {
    Vec3f brdf{0.0f};
    Vec3f localDirectionReflected{0.0f};
    float pdf{0.0f};
    float cosTheta{0};
    bool valid{false};
};

struct LightSample {
    Vec3f radiance{0.0f};
    Vec3f localDirectionToLight{0.0f};
    float pdf{0.0f};
    float cosThetaLight{0};
    bool valid{false};
};
