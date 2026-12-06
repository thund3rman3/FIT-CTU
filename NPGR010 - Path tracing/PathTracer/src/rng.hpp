#pragma once

#include <random>

class Rng {
public:
    explicit Rng(int aSeed = 1234)
        : mRng(aSeed) {
    }

    int GetInt() {
        return mDistInt(mRng);
    }

    uint GetUint() {
        return mDistUint(mRng);
    }

    float GetFloat(){
        return mDistFloat(mRng);
    }

    Vec2f GetVec2f() {
        float a = GetFloat();
        float b = GetFloat();

        return Vec2f(a, b);
    }

    Vec3f GetVec3f() {
        float a = GetFloat();
        float b = GetFloat();
        float c = GetFloat();

        return Vec3f(a, b, c);
    }

private:
    std::mt19937_64 mRng;
    std::uniform_int_distribution<int> mDistInt;
    std::uniform_int_distribution<uint> mDistUint;
    std::uniform_real_distribution<float> mDistFloat;
};