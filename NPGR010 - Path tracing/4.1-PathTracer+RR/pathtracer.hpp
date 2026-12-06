#pragma once

#include <cassert>
#include <cmath>
#include <omp.h>
#include <ostream>
#include <vector>
// #include <print>

#include "framebuffer.hpp"
#include "lights.hpp"
#include "materials.hpp"
#include "renderer.hpp"
#include "rng.hpp"
#include "scene.hpp"

class PathTracer : public AbstractRenderer {
public:
    explicit PathTracer(const Scene &aScene, int aSeed = 1234)
        : AbstractRenderer(aScene), mRandomGenerator(aSeed) {
    }

    // radiance incident at “x - surfacePoint” from the direction “omegaInAtX”
    // (“omegaInAtX” is pointing *away* from “x”)
    Vec3f estimateLin(Ray &ray) {
        Vec3f throughput(1.0f);
        Vec3f accum(0.0f);
        while (true) // biased - solve only first “maxLength” terms of Neumann series
        {
            const auto hit = mScene.FindClosestIntersection(ray);
            Vec3f omegaOut = -ray.direction;

            if (!hit.has_value()) {
                // ray leaves the scene – it “hits” the background
                const auto *bg = mScene.GetBackground();
                return bg ? accum + throughput * mScene.GetBackground()->Evaluate(omegaOut) : Vec3f(0.0f);
            }
            if (hit->lightID >= 0) {
                // ray happened to directly hit a light source
                accum += throughput * mScene.GetLightPtr(hit->lightID)->Evaluate(omegaOut);
                break;
            }

            // now estimate the reflected radiance
            const Vec3f surfacePoint = ray.origin + ray.direction * hit->distance;
            CoordinateFrame frame;
            frame.SetFromZ(hit->normal);
            const Vec3f wo = frame.ToLocal(omegaOut);
            const Material &mat = mScene.GetMaterial(hit->materialID);

            auto [localOutDir, brdf, pdf] = mat.SampleBRDF(wo, mRandomGenerator);
            float cosTheta = localOutDir.z;

            if (cosTheta <= 0.0f || brdf.Max() <= 0.0f || pdf <= 0.0f)
                break;

            throughput *= brdf * cosTheta / pdf;

            float survivalProb = std::min(1.0f, throughput.Max());
            if (mRandomGenerator.GetFloat() < survivalProb) {
                throughput /= survivalProb;
                ray = Ray(surfacePoint, frame.ToWorld(localOutDir), EPSILON_RAY);
            }
            else
                break;
        }
        return accum;
    }

    void RunIteration() override {
        const int resolutionX = static_cast<int>(mScene.mCamera.mResolution.x);
        const int resolutionY = static_cast<int>(mScene.mCamera.mResolution.y);
        Vec3f Lo;

        for (int pixelID = 0; pixelID < resolutionX * resolutionY; pixelID++) {
            const int x = pixelID % resolutionX;
            const int y = pixelID / resolutionX;

            const Vec2f sample = Vec2f(static_cast<float>(x), static_cast<float>(y)) + mRandomGenerator.GetVec2f();
            Ray ray = mScene.mCamera.GenerateRay(sample);
            Lo = estimateLin(ray);
            mFramebuffer.AddColor(sample, Lo);
        }
        mIterations++;
    }

public:
    Rng mRandomGenerator;

private:
    Vec3f EmittedRadiance(const Ray &ray, const std::optional<Intersection> &hit) const {
        if (!hit.has_value()) {
            const auto *bg = mScene.GetBackground();
            return bg ? bg->Evaluate(ray.direction) : Vec3f(0.0f);
        }
        if (hit->lightID >= 0) {
            return mScene.GetLightPtr(hit->lightID)->Evaluate(-ray.direction);
        }
        return Vec3f(0.0f);
    }
};
