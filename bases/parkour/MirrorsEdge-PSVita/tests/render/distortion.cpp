// Filled from Cg by test_surfaces.py. Model the arithmetic before U8 blending.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <random>

struct float2 {
    float x, y;
    float2(float a, float b) : x(a), y(b) {}
    float2 operator-() const { return {-x,-y}; }
    float2 operator+(float2 b) const { return {x+b.x,y+b.y}; }
    float2 operator-(float2 b) const { return {x-b.x,y-b.y}; }
    float2 operator-(float b) const { return {x-b,y-b}; }
    float2 operator*(float2 b) const { return {x*b.x,y*b.y}; }
    float2 operator*(float b) const { return {x*b,y*b}; }
    void operator*=(float b) { x*=b; y*=b; }
};
struct float4 {
    float2 xy, zw;
    float4(float2 a, float2 b) : xy(a), zw(b) {}
    float4(float a, float b, float c, float d) : xy(a,b), zw(c,d) {}
    float4 operator/(float b) const { return {xy.x/b,xy.y/b,zw.x/b,zw.y/b}; }
};
float dot(float2 a, float2 b) { return a.x*b.x+a.y*b.y; }
float unit(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
float4 saturate(float4 a) { return {unit(a.xy.x),unit(a.xy.y),unit(a.zw.x),unit(a.zw.y)}; }
struct Field { float2 rg; };
struct Scene {};
Field tex2D(Field field, float2) { return field; }
float4 tex2D(float4 offsets, float2) { return offsets; }
// Return the addressed UV of a CLAMP scene, before bilinear filtering.
float2 tex2D(Scene, float2 uv) { return {unit(uv.x),unit(uv.y)}; }

float2 pan(float2 aTexcoord, float4 uField) {
    float2 uv(0,0);
    // FIELD_UV
    return uv;
}
float4 accumulate(Field field, float uScale) {
    float2 vTexcoord(0,0);
    // ACCUMULATE
}
float4 water(float alpha) {
    // WATER
}
float2 resolve(float2 vTexcoord, float4 offsets) {
    Scene scene;
    // RESOLVE
}

void check(float4 result, float x, float y) {
    // SM3 dp2add, texkill, signed clamp, split to RG and BA.
    if (x*x+y*y < .1f) x=y=0;
    auto positive = [](float v) { return v <= 0 ? 0.f : v >= 255 ? 1.f : v/255.f; };
    assert(result.xy.x == positive(x) && result.xy.y == positive(y));
    assert(result.zw.x == positive(-x) && result.zw.y == positive(-y));
}

int main() {
    for (unsigned i=0; i<256; ++i) for (unsigned j=0; j<256; ++j) {
        const Field field{{i/255.f,j/255.f}};
        for (float scale : {0.f, .0625f, .5f, 4.f})
            check(accumulate(field,scale), (int(i)-128)*4*scale, (int(j)-128)*4*scale);
    }
    const float edge=std::sqrt(.1f)/4;
    for (float scale : {std::nextafter(edge,0.f),edge,std::nextafter(edge,1.f)})
        check(accumulate({{129/255.f,128/255.f}},scale), 4*scale, 0);
    for (float a : {-8.f,-.01f,-.005f,-0.f,0.f,.005f,.01f,1.f,8.f}) check(water(a),40*a,40*a);

    for (unsigned seed : {34019u,71569u,99041u}) {
        std::mt19937 gen(seed);
        auto sample = [&] { return float(gen() & 65535)/65535; };
        for (int i=0; i<10000; ++i) {
            const float2 a(sample()*4-2,sample()*4-2), b(sample(),sample());
            const float4 transform(3,-2,sample(),sample());
            const float t=sample();
            const auto v=pan(a,transform)*(1-t)+pan(b,transform)*t;
            const auto p=a*(1-t)+b*t;
            assert(std::abs(v.x-(3*p.x+transform.zw.x)) < 2e-6f);
            assert(std::abs(v.y-(-2*p.y+transform.zw.y)) < 2e-6f);
            const float4 d(sample(),sample(),sample(),sample());
            auto uv=resolve(b,d);
            assert(uv.x == unit(b.x+(d.xy.x-d.zw.x)/4));
            assert(uv.y == unit(b.y+(d.zw.y-d.xy.y)/4));
            uv=resolve(b,accumulate({{128/255.f,128/255.f}},10));
            assert(uv.x==b.x && uv.y==b.y);
        }
    }
    const auto lo=resolve({0,0},{0,1,1,0}), hi=resolve({1,1},{1,0,0,1});
    assert(lo.x==0 && lo.y==0 && hi.x==1 && hi.y==1);
    std::puts("262144 field checks, threshold, water, 30000 pan/resolve/identity checks and corners passed");
}
