#pragma once

#include <cmath>
#include <optional>
#include <tuple>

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

    void RunIteration() override {
        const int resolutionX = static_cast<int>(mScene.mCamera.mResolution.x);
        const int resolutionY = static_cast<int>(mScene.mCamera.mResolution.y);

        for (int pixelID = 0; pixelID < resolutionX * resolutionY; pixelID++) {
            const int x = pixelID % resolutionX;
            const int y = pixelID / resolutionX;

            const Vec2f sample = Vec2f(static_cast<float>(x), static_cast<float>(y)) + mRandomGenerator.GetVec2f();
            Ray ray = mScene.mCamera.GenerateRay(sample);
            Vec3f Lo = TracePath(ray);
            mFramebuffer.AddColor(sample, Lo);
        }
        mIterations++;
    }

private:
    Vec3f TracePath(Ray ray) {
        auto hit = mScene.FindClosestIntersection(ray);
        if (!hit || hit->lightID >= 0)
            return EmittedRadiance(ray, hit);

        Vec3f throughput(1.0f);
        Vec3f accum(0.0f);

        while (true) {
            ShadingPoint p(ray, hit.value());
            const Material &mat = mScene.GetMaterial(hit->materialID);
            // BRDF Sampling
            BrdfSample b = SampleBRDF(p, mat);
            // Light Sampling
            Vec3f estimatedRadiance = MisLightsContribution(p, mat);

            if (b.valid) {
                Vec3f worldDirectionReflected = p.frame.ToWorld(b.localDirectionReflected);
                ray = Ray(p.worldPosition, worldDirectionReflected, EPSILON_RAY); // for next iteration
                hit = mScene.FindClosestIntersection(ray); // for next iteration
                estimatedRadiance += MisBrdfContribution(b, hit, ray);
            }
            accum += throughput * estimatedRadiance;
            if (!b.valid)
                break;

            throughput *= b.brdf * b.cosTheta / b.pdf;
            if (!RussianRoulette(throughput, mRandomGenerator) || !hit.has_value() || hit->lightID >= 0)
                break;
        }
        return accum;
    }


    Vec3f EmittedRadiance(const Ray &ray, const std::optional<Intersection> &hit) const {
        if (!hit.has_value()) {
            const auto *bg = mScene.GetBackground();
            return bg ? bg->Evaluate(ray.direction) : Vec3f(0.0f);
        }
        if (hit->lightID >= 0)
            return mScene.GetLightPtr(hit->lightID)->Evaluate(-ray.direction);

        return Vec3f(0.0f);
    }

    LightSample SampleLight(const ShadingPoint &p, const AbstractLight &light) {
        Vec3f pointOnLight(0.0f);
        LightSample l;
        std::tie(pointOnLight, l.radiance, l.pdf) = light.SamplePointOnLight(p.worldPosition, mRandomGenerator);
        Vec3f directionPointToLight = pointOnLight - p.worldPosition;
        float distance = std::sqrt(directionPointToLight.LenSqr());
        directionPointToLight = directionPointToLight / distance; // normalization
        l.localDirectionToLight = p.frame.ToLocal(directionPointToLight);
        l.cosThetaLight = l.localDirectionToLight.z;
        if (l.cosThetaLight <= 0.0f || l.radiance.Max() <= 0.0f || l.pdf <= 0.0f)
            return l;

        Ray shadowRay(p.worldPosition, directionPointToLight, EPSILON_RAY);
        l.valid = !mScene.FindAnyIntersection(shadowRay, distance);
        return l;
    }

    Vec3f MisLightsContribution(const ShadingPoint &p, const Material &mat) {
        Vec3f emittedRadiance(0.0f);
        for (int i = 0; i < mScene.GetLightCount(); i++) {
            const AbstractLight *light = mScene.GetLightPtr(i);
            if (!light)
                continue;

            LightSample l = SampleLight(p, *light);
            if (!l.valid)
                continue;

            Vec3f brdf = mat.EvaluateBRDF(p.directionFromPoint, l.localDirectionToLight);
            float pdfAsIfFromBrdf_Light = light->IsPoint()
                                              ? 0.0f
                                              : mat.EvalPdf(p.directionFromPoint, l.localDirectionToLight);
            float weightLight = BalanceHeuristic(l.pdf, pdfAsIfFromBrdf_Light);
            emittedRadiance += weightLight * l.radiance * brdf * l.cosThetaLight / l.pdf;
        }
        return emittedRadiance;
    }

    BrdfSample SampleBRDF(const ShadingPoint &p, const Material &mat) {
        BrdfSample b;
        std::tie(b.localDirectionReflected, b.brdf, b.pdf) = mat.SampleBRDF(p.directionFromPoint, mRandomGenerator);
        b.cosTheta = b.localDirectionReflected.z;
        b.valid = b.cosTheta > 0.0f && b.brdf.Max() > 0.0f && b.pdf > 0.0f;
        return b;
    }

    float GetLightPdfFromHit(const std::optional<Intersection> &hit, const Ray &ray) const {
        if (hit.has_value() && hit->lightID >= 0) {
            const Vec3f lightPoint = ray.origin + ray.direction * hit->distance;
            int hitLight = hit->lightID;
            return mScene.GetLightPtr(hitLight)->PDF(ray.origin, lightPoint);
        }
        if (!hit.has_value()) {
            const auto *bg = mScene.GetBackground();
            return bg ? bg->PDF(ray.origin, ray.origin) : 0.0f;
        }
        return 0.0f;
    }

    Vec3f MisBrdfContribution(const BrdfSample &b, const std::optional<Intersection> &hit, const Ray &ray) const {
        Vec3f emittedRadiance = EmittedRadiance(ray, hit);
        if (emittedRadiance.Max() <= 0.0f)
            return emittedRadiance;

        float pdfAsIfFromLight_Brdf = GetLightPdfFromHit(hit, ray);
        float weightBrdf = BalanceHeuristic(b.pdf, pdfAsIfFromLight_Brdf);
        return weightBrdf * emittedRadiance * b.brdf * b.cosTheta / b.pdf;
    }

private:
    Rng mRandomGenerator;
};
