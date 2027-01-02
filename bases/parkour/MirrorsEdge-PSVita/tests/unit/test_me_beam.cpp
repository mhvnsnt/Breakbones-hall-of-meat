#include "test.h"
#include "../../tools/me_beam_half.h"
#include "../../tools/me_beam_material.h"
#include "vita/beam_sides.h"
#include <limits>

namespace {
using namespace amr;
using namespace amr::me;
using namespace amr::me::graph;

// The cone of the PC as a graph: two textures read at the reflection of the eye.
Program cone(float opacity, float bias_scale, int along = 2, int spot = 2) {
    Program p;
    p.textures = {nullptr,nullptr};
    const int r = p.emit({Op::Reflect});
    const int root = p.emit({Op::Power,p.emit({Op::Multiply,p.emit({Op::Add,p.select(r,4),p.constant(8)}),p.constant(.85f)}),
                             p.constant(.5f)});
    const int at = p.emit({Op::Add,p.emit({Op::Divide,p.select(r,3),root}),p.constant(.5f)});
    const int uv = p.emit({Op::Coord,0,0,0,{1,1}});
    Node side{Op::Sample,p.emit({Op::Append,p.select(at,1),p.select(uv,2)}),0};
    side.clamp_v = true;
    const int a = p.select(p.emit(side),along);
    const int b = p.select(p.emit({Op::Sample,at,1}),spot);
    const int depth = p.select(p.emit({Op::View,0,1}),4);
    const int eye = p.emit({Op::Clamp,p.emit({Op::Multiply,depth,p.constant(.005f)}),p.constant(0),p.constant(1)});
    const int all = p.emit({Op::Multiply,p.constant(opacity),p.emit({Op::Multiply,eye,p.emit({Op::Multiply,a,b})})});
    p.coverage = p.emit({Op::Fade,all,p.constant(.5f),0,{bias_scale}});
    p.emission = p.emit({Op::Constant,0,0,0,{1,.8f,.6f,1},3});
    p.color = p.emit({Op::Multiply,p.emission,p.coverage});
    return p;
}

Program shaft(float strength, bool card, float speed = .006f) {
    Program p;
    p.textures = {nullptr};
    const int uv = p.emit({Op::Coord,0,0,0,{1,1}});
    const int one = p.emit({Op::Pan,p.emit({Op::Coord,0,0,0,{.3f,.01f}}),0,0,{.01f,.01f}});
    const int slow = p.emit({Op::Coord,0,0,0,{.2f,.01f}});
    const int moved = p.emit({Op::Append,p.emit({Op::Add,p.constant(1),p.select(slow,1)}),p.select(slow,2)});
    const int two = p.emit({Op::Pan,moved,0,0,{-.001f,speed}});
    auto times = [&](int a, int b) { return p.emit({Op::Multiply,a,b}); };
    auto clamp = [&](int a) { return p.emit({Op::Clamp,a,p.constant(0),p.constant(1)}); };
    auto ends = [&](int bits) { const int x = p.select(uv,bits); return times(x,p.emit({Op::Invert,x})); };
    const int shape = card ? clamp(times(p.constant(3),times(ends(2),ends(1)))) : clamp(ends(2));
    const int noise = times(p.constant(5),times(p.select(p.emit({Op::Sample,one,0}),2),p.select(p.emit({Op::Sample,two,0}),2)));
    const int eye = clamp(times(p.select(p.emit({Op::View,0,1}),4),p.constant(.0005f)));
    const int facing = p.emit({Op::Invert,times(p.constant(2),p.emit({Op::Fresnel,0,1,0,{1}}))});
    const int body = times(shape,times(times(noise,eye),p.emit({Op::Invert,p.select(uv,2)})));
    const int all = times(times(facing,body),p.constant(strength));
    p.coverage = clamp(p.emit({Op::Fade,all,p.constant(.5f),0,{400}}));
    p.emission = p.emit({Op::Constant,0,0,0,{.3f,.4f,.65f,1},3});
    p.color = times(p.emission,p.coverage);
    return p;
}

// A closed box seen from inside.
beam::Rooms box(const beam::V3& lo, const beam::V3& hi) {
    beam::Rooms r(lo,hi);
    for (int k=0;k<3;++k) for (int side=0;side<2;++side) {
        const int i = (k+1)%3, j = (k+2)%3;
        beam::V3 c[4];
        for (int n=0;n<4;++n) {
            c[n][k] = side ? hi[k] : lo[k];
            c[n][i] = (n == 1 || n == 2) ? hi[i] : lo[i];
            c[n][j] = n >= 2 ? hi[j] : lo[j];
        }
        if (side) { r.add(c[0],c[1],c[2],false); r.add(c[0],c[2],c[3],false); }
        else { r.add(c[0],c[2],c[1],false); r.add(c[0],c[3],c[2],false); }
    }
    return r;
}
}  // namespace

TEST(me_beam_graph_is_recognised_by_its_numbers) {
    auto m = beam::match(cone(.3f,500));
    CHECK(m.has_value());
    if (m) {
        CHECK(m->light.kind == beam::Kind::Cone);
        CHECK_NEAR(m->light.wall,250,1e-2f);
        CHECK_NEAR(m->light.eye,200,1e-2f);
        CHECK_NEAR(m->color[0],.3f,1e-3f);
        CHECK_NEAR(m->color[1],.24f,1e-3f);
        CHECK_EQ(m->first.texture,0);
        CHECK_EQ(m->first.channel,1);
        CHECK(m->first.clamp_v && !m->second.clamp_v);
        CHECK_EQ(m->second.texture,1);
        CHECK(beam::pack(m->light).has_value());
    }
    m = beam::match(cone(1,1000,1,8));
    CHECK(m && m->light.wall == 500 && m->first.channel == 0 && m->second.channel == 3);

    for (bool card : {false,true}) {
        m = beam::match(shaft(5,card));
        CHECK(m.has_value());
        if (!m) continue;
        CHECK(m->light.kind == (card ? beam::Kind::Card : beam::Kind::Shaft));
        CHECK_NEAR(m->light.strength,5,1e-2f);
        CHECK_NEAR(m->light.eye,2000,1e-1f);
        CHECK_NEAR(m->light.wall,200,1e-2f);
        CHECK_NEAR(m->color[2],.65f,1e-5f);
    }
    // A weak shaft is never clamped, so a strength without a code of its own moves to the colour.
    m = beam::match(shaft(.5f,false));
    CHECK(m && m->light.strength == 1 && beam::pack(m->light));
    if (m) CHECK_NEAR(m->color[2],.325f,1e-3f);
    // Almost the same graph is not a beam: another speed, a squared fade, light that depends on the place.
    CHECK(!beam::match(shaft(5,false,.02f)));
    auto odd = cone(.3f,500);
    odd.coverage = odd.emit({Op::Multiply,odd.coverage,odd.coverage});
    CHECK(!beam::match(odd));
    auto tinted = cone(.3f,500);
    tinted.emission = tinted.emit({Op::Coord,0,0,0,{1,1}});
    CHECK(!beam::match(tinted));
}

namespace {
// Most light that a triangle gives to eyes behind it, close and far, over random pixels.
float light_from_behind(const beam::V3 (&at)[3], const beam::Corner (&c)[3], beam::Dice& dice, int tries) {
    const beam::Light l{beam::Kind::Shaft,50,200,15};
    const beam::V3 e{at[1][0]-at[0][0],at[1][1]-at[0][1],at[1][2]-at[0][2]}, f{at[2][0]-at[0][0],at[2][1]-at[0][1],at[2][2]-at[0][2]};
    beam::V3 side{e[2]*f[1]-e[1]*f[2],e[0]*f[2]-e[2]*f[0],e[1]*f[0]-e[0]*f[1]};
    const float size = std::sqrt(beam::dot(side,side));
    std::array<uint8_t,12> bytes[3];
    for (int j=0;j<3;++j) {
        auto open = c[j];
        open.u = open.v = .3f;
        open.room.fill(800);
        bytes[j] = beam::pack(open);
    }
    float most = 0;
    for (int n=0;n<tries;++n) {
        float w[3] = {dice(),dice(),dice()};
        const float sum = w[0]+w[1]+w[2];
        for (auto& x : w) x /= sum;
        // From the near plane on, most of them close and at a flat angle.
        const float away = beam::near_plane*std::pow(100.f,dice()*dice()), turn = 6.2831853f*dice(), rise = dice()*dice();
        beam::V3 eye{};
        const float el = std::sqrt(beam::dot(e,e));
        const beam::V3 s{side[0]/size,side[1]/size,side[2]/size}, x{e[0]/el,e[1]/el,e[2]/el};
        const beam::V3 y{s[1]*x[2]-s[2]*x[1],s[2]*x[0]-s[0]*x[2],s[0]*x[1]-s[1]*x[0]};
        const float flat = std::sqrt(1-rise*rise);
        for (int k=0;k<3;++k) {
            const float pixel = w[0]*at[0][k]+w[1]*at[1][k]+w[2]*at[2][k];
            eye[k] = pixel+away*(flat*(std::cos(turn)*x[k]+std::sin(turn)*y[k])-rise*s[k]);
        }
        most = std::max(most,beam::at_pixel(l,[&](int j, int k) { return at[j][k]; },[&](int j) { return bytes[j].data(); },
                                            w,eye.data(),away+.01f,[](int, float, float) { return 1.f; }));
    }
    return most;
}

// A tube along z around the origin, packed as the cook does, with its outside shown and two triangles per side.
struct Tube { std::vector<vita::SceneVertex> vertices; std::vector<uint16_t> indices; };
Tube tube(float radius, float length, float lean = 0, int sides = 16) {
    Tube t;
    for (int i=0;i<=sides;++i) for (int end=0;end<2;++end) {
        const float a = 6.2831853f*i/sides;
        beam::Corner c;
        c.normal = {std::cos(a+lean),std::sin(a+lean),0};
        c.tangent = {-std::sin(a+lean),std::cos(a+lean),0};
        vita::SceneVertex v;
        v.x = radius*std::cos(a); v.y = radius*std::sin(a); v.z = end ? length : 0;
        const auto b = beam::pack(c);
        std::memcpy(reinterpret_cast<uint8_t*>(&v)+12,b.data(),12);
        t.vertices.push_back(v);
        if (i < sides) for (int k : end ? std::array<int,3>{1,3,2} : std::array<int,3>{0,1,2})
            t.indices.push_back(uint16_t(2*i+k));
    }
    return t;
}
}  // namespace

TEST(me_beam_is_called_dark_behind_only_when_no_eye_there_sees_light) {
    beam::Dice dice;
    int dark = 0, refused = 0, right_to_refuse = 0;
    for (int n=0;n<3000;++n) {
        beam::V3 at[3]{};
        beam::Corner c[3];
        const float width = 20*std::pow(20.f,dice()), length = width*std::pow(20.f,dice()), lean = .7f*dice()*dice();
        at[1] = {length*(dice()-.5f),width,0};
        at[2] = {length,width*dice(),0};
        const float round = dice() < .5f ? 0 : .6f*dice()*(dice() < .7f ? 1 : -1), spin = .3f*dice()*dice();
        for (int j=0;j<3;++j) {
            // The triangle shows its +z side. Normals that open like a tube, or close, with some noise.
            beam::V3 v{lean*(2*dice()-1),lean*(2*dice()-1)+round*(at[j][1]/width-.5f),1}, t{1,spin*(2*dice()-1),0};
            for (auto* a : {&v,&t}) {
                const float s = std::sqrt(beam::dot(*a,*a));
                for (auto& x : *a) x /= s;
                if (a == &v) { const float up = beam::dot(v,t); for (int k=0;k<3;++k) t[k] -= up*v[k]; }
            }
            c[j].normal = v; c[j].tangent = t;
            c[j] = beam::unpack(beam::pack(c[j]).data());
        }
        const bool said = beam::dark_behind(at,c);
        const float light = light_from_behind(at,c,dice,said ? 1500 : 300);
        if (said) { ++dark; CHECK_NEAR(light,0,1e-6f); }
        else { ++refused; right_to_refuse += light > 1e-4f; }
    }
    // The case says something only if both answers come up, and if a careless yes would lose light.
    CHECK(dark > 300);
    CHECK(refused > 300);
    CHECK(right_to_refuse > 300);

    // From the other side the same triangle does shine: the rule knows its sides.
    const beam::V3 at[3] = {{0,0,0},{0,100,0},{100,0,0}}, mirrored[3] = {at[0],at[2],at[1]};
    beam::Corner flat[3];
    for (auto& x : flat) x.normal = {0,0,-1};
    CHECK(beam::dark_behind(at,flat) != beam::dark_behind(mirrored,flat));
    // No area: nothing is drawn. Almost none: its side is not known.
    CHECK(beam::dark_behind({at[0],at[0],at[1]},flat));
    CHECK(!beam::dark_behind({at[0],{100,.01f,0},{200,0,0}},flat));
}

TEST(me_beam_of_a_scene_shows_one_side_only_when_every_level_is_dark_behind) {
    using namespace vita;
    std::vector<SceneMaterial> materials(3);
    const auto material = [](beam::Kind kind) {
        return kMaterialAdditive | kMaterialVertexLight | SceneMaterial::kBaseTint | *beam::pack({kind,200,2000,5});
    };
    materials[0].flags = material(beam::Kind::Shaft) | kMaterialTwoSided;
    materials[1].flags = material(beam::Kind::Cone) | kMaterialTwoSided;
    materials[2].flags = material(beam::Kind::Shaft);
    const auto good = tube(200,800), leaning = tube(200,800,.7f);
    const auto marked = [&](const Tube& near_, const Tube& far_, int material, int actor = -1) {
        std::vector<SceneDraw> draws(1);
        draws[0].vertex_count = uint32_t(near_.vertices.size()+far_.vertices.size());
        draws[0].material_index = material;
        draws[0].binding_index = actor;
        auto vertices = near_.vertices;
        vertices.insert(vertices.end(),far_.vertices.begin(),far_.vertices.end());
        BeamSides sides(draws,materials,vertices.data());
        sides.add(0,uint32_t(near_.indices.size()),[&](uint32_t k) { return near_.indices[k]; });
        sides.add(0,uint32_t(far_.indices.size()),[&](uint32_t k) { return uint32_t(near_.vertices.size())+far_.indices[k]; });
        const unsigned n = sides.mark(draws);
        CHECK_EQ(n,(draws[0].flags & kSceneDarkBehind) ? 1u : 0u);
        return n == 1;
    };
    CHECK(marked(good,good,0));
    CHECK(!marked(good,leaning,0));   // one level of detail is enough
    CHECK(!marked(leaning,good,0));
    CHECK(!marked(good,good,1));      // a cone shines on both sides
    CHECK(!marked(good,good,2));      // shows one side already
    CHECK(!marked(good,good,0,0));    // an actor can stretch or mirror it
    auto inside_out = good;
    for (size_t k=0;k<inside_out.indices.size();k+=3) std::swap(inside_out.indices[k],inside_out.indices[k+1]);
    CHECK(!marked(inside_out,inside_out,0));
    for (auto kind : {beam::Kind::Plane, beam::Kind::AnimatedPlane}) {
        materials[0].flags = kMaterialAdditive | kMaterialVertexLight | SceneMaterial::kBaseTint |
                             kMaterialTwoSided | *beam::pack({kind,0,200,1});
        CHECK(marked(good,good,0));
        CHECK(!marked(good,leaning,0));
        CHECK(!marked(inside_out,good,0));
        CHECK(!marked(good,good,0,0));
    }
    // A draw whose triangles nobody showed to the rule stays as it is.
    std::vector<SceneDraw> draws(1);
    draws[0].material_index = 0;
    draws[0].vertex_count = uint32_t(good.vertices.size());
    CHECK_EQ(BeamSides(draws,materials,good.vertices.data()).mark(draws),0u);
}

// The programs of shafts and cards keep most of their values in 16 bits (tools/me_beam_half.h).
TEST(me_beam_in_16_bits_stays_within_a_step_of_the_frame) {
    beam::Dice dice;
    for (const bool cut : {false,true}) {
        const beam::Half h{cut};
        // No light, no change: the frame of a pixel that a beam only touches keeps every code.
        for (int code=0;code<256;++code) CHECK_EQ(beam::add_half(code,.7f,0,h),code);
        size_t over = 0, lit = 0;
        double sum = 0;
        constexpr int tries = 200000;
        for (int n=0;n<tries;++n) {
            const beam::Light l{n & 1 ? beam::Kind::Shaft : beam::Kind::Card,200,2000,1+std::floor(10*dice())};
            beam::Pixel p;
            p.view = {2*dice()-1,2*dice()-1,2*dice()-.7f};
            p.u = dice(); p.v = dice();
            p.depth = beam::near_plane+3000*dice()*dice();
            const beam::V3 ray{6000*dice()-3000,6000*dice()-3000,1000*dice()-500}, room{900*dice()-50,900*dice(),700*dice()};
            p.gap = beam::gap(room,ray,p.depth);
            const float noise[2] = {dice(),dice()};
            const float full = std::max(beam::shade(l,p,[&](int k, float, float) { return noise[k]; }),0.f);
            const float half = beam::shade_half(l,p,ray,room,noise[0],noise[1],h);
            const float colour = 1.5f*dice();
            const int code = int(256*dice()), before = beam::add_full(code,colour,full), now = beam::add_half(code,colour,half,h);
            const int d = std::abs(now-before);
            lit += before > code;
            over += d > 1;
            sum += d;
            if (before < 64) CHECK(d <= 1);
            CHECK(d <= 2);
        }
        CHECK(lit > tries/10);
        CHECK(over <= (cut ? 5u : 0u));
        CHECK(sum/tries < .05);
    }
}

TEST(me_beam_masked_planes_keep_the_side_mask_and_the_authored_clock) {
    using namespace beam;
    const Light fixed{Kind::Plane,0,200,1}, moving{Kind::AnimatedPlane,0,200,10};
    CHECK(!pack({Kind::Plane,250,200,1}));
    CHECK(!pack({Kind::Card,0,200,1}));
    CHECK_EQ(fades(fixed)[1],0.f);
    CHECK_EQ(fades(fixed)[2],0.f);
    CHECK_EQ(fades(moving)[2],1.f);
    CHECK_EQ(channel(Kind::Plane,0),1);
    CHECK_EQ(channel(Kind::AnimatedPlane,1),3);
    const auto sample=[](int layer,float u,float v) { return layer ? u+v : .5f; };
    Pixel p{{0,0,1},.5f,.5f,210,0};
    // Shape = 1/32, side = 1/2. Neither material reads the room.
    const auto t=scroll(10);
    CHECK_NEAR(shade(fixed,p,sample,t),.155f/64,1e-7f);
    CHECK_NEAR(shade(moving,p,sample),10*.155f*.105f/64,1e-7f);
    CHECK_NEAR(shade(moving,p,sample,t),10*.355f*1.155f/64,1e-7f);
    p.gap=900;
    p.depth=110;
    CHECK_NEAR(shade(fixed,p,sample),.155f/128,1e-7f);
    p.view={.6f,0,.8f};
    CHECK_NEAR(shade(fixed,p,sample),.155f/128*(1-2*std::pow(.2f,.8f)),1e-7f);
    p.view={.8f,0,.6f};
    CHECK(shade(fixed,p,sample)>0);
    p.view={std::sqrt(1-.55f*.55f),0,.55f};
    CHECK_EQ(shade(fixed,p,sample),0.f);
    p.view={0,0,1};
    for (float end : {0.f,1.f}) {
        p.u=end; p.v=.5f;
        CHECK_EQ(shade(moving,p,sample,t),0.f);
        p.u=.5f; p.v=end;
        CHECK_EQ(shade(fixed,p,sample),0.f);
    }
}

// Compare interpolating the noise coordinates and eye fade with computing
// them per fragment. Clamp the fade only after perspective interpolation.
TEST(me_beam_plane_interpolates_the_fixed_and_scrolling_coordinates) {
    using namespace beam;
    for (bool moving : {false,true}) for (double t : {0.,.01,49.75,100.,1199.99}) {
        const auto offsets = scroll(moving ? t : 0.);
        const auto original = scroll(t);
        const auto fade = fades({moving ? Kind::AnimatedPlane : Kind::Plane,0,200,1});
        for (int i=0;i<=32;++i) for (int j=0;j<=32-i;++j) {
            const float a = i/10.f, b = j/110.f, c = (32-i-j)/1600.f;
            const auto mix = [&](float x,float y,float z) { return (a*x+b*y+c*z)/(a+b+c); };
            const float u=mix(0,1,0), v=mix(0,0,1);
            const auto eye = [&](float w) { return w*fade[0]+fade[3]; };
            CHECK_NEAR(mix(eye(10),eye(110),eye(1600)),eye(mix(10,110,1600)),2e-6f);
            for (int layer=0;layer<=int(moving);++layer) {
                const float scale = layer ? .2f : .3f;
                const float x=offsets[layer*2], y=offsets[layer*2+1];
                CHECK_NEAR(mix(x,x+scale,x),u*scale+float(moving)*original[layer*2],5e-7f);
                CHECK_NEAR(mix(y,y,y+.01f),v*.01f+float(moving)*original[layer*2+1],5e-7f);
            }
        }
    }
}

// b7e9e3059 vs tex_beam_noise_v + tex_beam_plane_f. Evaluate all three
// samples independently, including dark texels and a changing second layer.
// The samples are UNORM. For invalid inputs the host saturate maps NaN to
// zero, so neither the comparison nor the byte conversion can swallow NaN.
TEST(me_beam_plane_grid_keeps_the_frame_within_one_step) {
    using namespace beam;
    const auto sat = [](float x) { return x > 0 ? (x < 1 ? x : 1.f) : 0.f; };
    const float boundary = 1-std::pow(.5f,1/.8f);
    const float tiny = std::numeric_limits<float>::min(), huge = std::numeric_limits<float>::max();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float uv[] = {0, 1/255.f, .125f, 1/3.f, .5f, .875f, 254/255.f, 1};
    const float angles[] = {-1,-0.f,.5f,std::nextafter(boundary,0.f),boundary,std::nextafter(boundary,1.f),
                            .6f,.8f,.95f,std::nextafter(1.f,0.f),1};
    const float depths[] = {-huge,0,9,std::nextafter(10.f,0.f),10,std::nextafter(10.f,11.f),
                            110,std::nextafter(210.f,0.f),210,65536,huge,INFINITY,nan};
    const float masks[] = {0,1/255.f,.5f,1};
    for (bool cut : {false,true}) {
        const Half h{cut};
        unsigned pixels = 0, changed = 0, lit = 0, over = 0;
        int worst = 0;
        const auto compare = [&](bool moving, float u, float v, V3 view, float depth,
                                 float side, float first, float second, float exposure) {
            const Light lamp{moving ? Kind::AnimatedPlane : Kind::Plane,0,200,moving ? 10.f : 1.f};
            const auto fade = fades(lamp);
            const float length2 = dot(view,view);
            const float nz = length2 > 0 ? view[2]/std::sqrt(length2) : 0;
            const float facing = 1-2*std::pow(1-sat(nz),.8f);
            const float eye = sat(fade[0]*depth+fade[3]);
            const float shape = u*(1-u)*v*(1-v)*(1-v);
            const float noise = first*(1+(second-1)*fade[2]);
            const float original = sat(lamp.strength*facing*eye*shape*side*noise);

            // Affine varyings of the card path, before the per-pixel clamp.
            const float one[] = {u,v,1-v,lamp.strength}, two[] = {1-u,1-v,depth*fade[0]+fade[3]};
            const float cosine = sat(view[2]*(1/std::sqrt(length2 > tiny ? length2 : tiny)));
            const float face = 1-2*std::pow(1-cosine,.8f);
            const bool dark = face <= 0 || side <= 0;
            const float area = one[0]*two[0]*one[1]*one[2]*two[1];
            const float sample = first*(moving ? second : 1);
            const float light = dark ? 0 : h(sat(one[3]*face*sat(two[2])*area*side*sample));
            const int code = int(pixels++ & 255);
            for (float channel : {1.f,.85f,.5f}) {
                const float colour = channel*exposure*(moving ? 1.f : 2.f);
                const int before = add_full(code,colour,original);
                const int after = dark ? code : add_half(code,colour,light,h);
                const int diff = std::abs(after-before);
                if (diff > worst) worst = diff;
                over += diff > 1 || (original == 0 && after != code);
                changed += diff != 0;
                lit += before != code;
            }
        };
        for (bool moving : {false,true}) for (float u : uv) for (float v : uv)
            for (float z : angles) for (float depth : depths) for (float side : masks)
                for (float a : masks) for (float b : masks)
                    compare(moving,u,v,{std::sqrt(1-z*z),0,z},depth,side,a,b,1);
        for (const V3 view : {V3{}, V3{nan,0,0}, V3{0,0,nan}, V3{0,0,INFINITY}, V3{0,0,huge},
                              V3{0,0,tiny}, V3{0,0,-0.f}})
            compare(true,.5f,.5f,view,210,1,1,1,1);
        for (uint32_t seed : {0x51797ab3u,0x93a01c61u,0xbf4a93f5u}) {
            Dice dice{seed};
            for (int i=0;i<20000;++i) {
                const float u=dice(), v=dice(), z=dice(), depth=400*dice();
                const float side=dice(), a=dice(), b=dice(), exposure=4*dice();
                compare(i%2,u,v,{std::sqrt(1-z*z),0,z},depth,side,a,b,exposure);
            }
        }
        std::printf("plane cut=%d rgb=%u lit=%u changed=%u worst=%d over=%u\n",
                    cut,3*pixels,lit,changed,worst,over);
        CHECK(lit > 10000);
        CHECK_EQ(over,0u);
    }
}

TEST(me_beam_numbers_survive_the_scene_file) {
    for (const auto l : {beam::Light{beam::Kind::Cone,250,200,1}, beam::Light{beam::Kind::Card,200,2000,10},
                         beam::Light{beam::Kind::Plane,0,200,1}, beam::Light{beam::Kind::AnimatedPlane,0,200,10}}) {
        const auto bits = beam::pack(l);
        CHECK(bits.has_value());
        vita::SceneMaterial m;
        m.flags = vita::kMaterialAdditive | vita::SceneMaterial::kBaseTint | *bits;
        CHECK(m.has_added_light() && !m.is_beam());
        m.flags |= vita::kMaterialVertexLight;
        CHECK(m.is_beam());
        const auto back = beam::unpack(m.flags);
        CHECK(back.kind == l.kind && back.wall == l.wall && back.eye == l.eye && back.strength == l.strength);
        CHECK_EQ(*bits & ~beam::fields,0u);
    }
    vita::SceneMaterial old;
    old.flags = vita::kMaterialAdditive | vita::kMaterialVertexLight;
    CHECK(!old.is_beam() && !old.has_added_light());
    // A value without an exact code is refused, never rounded.
    CHECK(!beam::pack({beam::Kind::Cone,260,200,1}));
    CHECK(!beam::pack({beam::Kind::Cone,250,200,1.5f}));
    CHECK(!beam::pack({beam::Kind::Cone,250,4000,1}));

    beam::Dice dice;
    for (int n=0;n<500;++n) {
        beam::Corner c;
        c.u = dice(); c.v = dice();
        for (auto* v : {&c.normal,&c.tangent}) {
            for (auto& x : *v) x = 2*dice()-1;
            const float l = std::sqrt(beam::dot(*v,*v));
            for (auto& x : *v) x /= l;
        }
        for (auto& x : c.room) x = 1500*dice()-300;
        const auto b = beam::unpack(beam::pack(c).data());
        CHECK_NEAR(b.u,c.u,.5f/255+1e-6f);
        CHECK_NEAR(b.v,c.v,.5f/255+1e-6f);
        CHECK(beam::dot(b.normal,c.normal) > .9995f && beam::dot(b.tangent,c.tangent) > .9995f);
        for (int k=0;k<6;++k) CHECK_NEAR(b.room[k],std::clamp(c.room[k],-beam::room_below,beam::room_most),2.001f);
    }
}

TEST(me_beam_room_stops_at_the_front_of_walls) {
    const auto r = box({0,0,0},{600,400,300});
    CHECK_EQ(r.walls(),12u);
    auto a = r.around({100,150,200});
    const float expected[6] = {100,500,150,250,200,100};
    for (int k=0;k<6;++k) CHECK_NEAR(a[k],expected[k],1e-2f);
    // The top of a cone sits above the ceiling, in the lamp. The back of the ceiling must not
    // cut the beam under it: the floor is what counts.
    a = r.around({100,150,320});
    CHECK_NEAR(a[4],320,1e-2f);
    CHECK_NEAR(a[5],beam::Rooms::reach,1e-2f);
    CHECK_NEAR(r.around({100,150,320},{100,150,200})[5],-20,1e-2f);
    // A thin sheet with two sides stops both ways.
    beam::Rooms sheet({0,0,0},{10,10,10});
    sheet.add({-500,-500,50},{500,-500,50},{0,500,50},true);
    CHECK_NEAR(sheet.around({0,0,0})[5],50,1e-3f);
    CHECK_NEAR(sheet.around({0,0,90})[4],40,1e-3f);
}

TEST(me_beam_light_ends_on_the_wall_it_goes_through) {
    // A cone next to a wall: half of an edge is in the room, half behind the wall, in a corridor.
    auto r = box({0,0,0},{600,400,300});
    r.add({620,-900,-900},{620,900,-900},{620,900,900},true);  // back of the corridor wall
    r.add({900,-900,-900},{900,900,-900},{900,900,900},true);
    const beam::V3 middle{540,200,150}, in{560,200,150}, out{640,200,150};
    const auto a = r.around(in,middle), b = r.around(out,middle);
    CHECK_NEAR(a[1],40,1e-2f);
    CHECK_NEAR(b[1],-40,1e-2f);
    CHECK(r.around(out)[1] > 200);  // the corridor, which has nothing to do with this light
    // The other walls of the room stay the same planes for both corners.
    CHECK_NEAR(b[0],640,.6f);
    for (int k=2;k<6;++k) CHECK_NEAR(a[k],b[k],1e-2f);
    // Half way between the corners is the wall, where the interpolated room is zero.
    CHECK_NEAR(.5f*(a[1]+b[1]),0,1e-2f);
    // Through the edge of two walls both distances are negative.
    const auto c = r.around({650,430,150},middle);
    CHECK_NEAR(c[1],-50,1e-2f);
    CHECK_NEAR(c[3],-30,1.f);
}

TEST(me_beam_counts_a_beam_that_a_wall_cuts) {
    const auto r = box({0,0,0},{600,400,300});
    CHECK_NEAR(r.free_part({540,200,150},{640,200,150}),.6f,1e-4f);
    CHECK_EQ(r.free_part({540,200,150},{590,200,150}),1.f);
    // The back of a wall lets the light in, as for the rooms.
    CHECK_EQ(r.free_part({700,200,150},{540,200,150}),1.f);
}

TEST(me_beam_goes_on_behind_a_wall) {
    // The room of the lamp up to x = 600, a wall of 20, and a corridor from 620 to 900.
    auto r = box({0,0,0},{600,400,300});
    const auto sheet = [&](float x, bool back) {
        const beam::V3 a{x,-900,-900}, b{x,900,-900}, c{x,900,900}, d{x,-900,900};
        if (back) { r.add(a,b,c,false); r.add(a,c,d,false); }
        else { r.add(a,c,b,false); r.add(a,d,c,false); }
    };
    const beam::V3 lamp{500,200,150}, end{800,200,150};
    CHECK(!r.sees(lamp,end));
    // Which way round a sheet looks is a matter of its corners: the one that lets the beam in shows its front to the corridor.
    auto probe = box({0,0,0},{600,400,300});
    probe.add({620,-900,-900},{620,900,900},{620,900,-900},false);
    const bool turned = probe.sees({500,200,-100},{800,200,-100});
    sheet(620,!turned);
    sheet(900,turned);
    const auto place = r.behind(lamp,end);
    CHECK(place.has_value());
    if (!place) return;
    CHECK_NEAR(place->wall[0],600,1e-2f);
    CHECK(place->inside[0] > 620 && place->inside[0] < 630);
    CHECK(place->towards[0] < 0);
    CHECK_NEAR(r.around({700,200,150},place->inside)[0],80,.6f);   // to the wall of the corridor
    CHECK_NEAR(r.around({610,200,150},place->inside)[0],-10,.6f);  // in the wall: no light
    CHECK(!r.behind(lamp,{640,200,150}));                          // too little is left

    beam::Piece mesh;
    mesh.at = {{500,200,150},{800,300,150},{800,100,150}};
    mesh.corner.resize(3);
    mesh.corner[1].v = mesh.corner[2].v = 1;
    mesh.index = {0,1,2};
    const auto piece = beam::piece_behind(mesh,place->wall,place->towards);
    CHECK_EQ(piece.at.size(),4u);
    CHECK_EQ(piece.index.size(),6u);
    float area = 0;
    for (size_t j=0;j<piece.index.size();j+=3) {
        const auto &a = piece.at[piece.index[j]], &b = piece.at[piece.index[j+1]], &c = piece.at[piece.index[j+2]];
        const float turn = (b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
        CHECK(turn < 0);  // the same side as the mesh
        area -= turn/2;
    }
    CHECK_NEAR(area,30000*(1-1/9.f),1);
    for (size_t i=0;i<piece.at.size();++i) {
        CHECK(piece.at[i][0] > 599.9f);
        CHECK_NEAR(piece.corner[i].v,(piece.at[i][0]-500)/300,1e-3f);
    }
    CHECK(beam::piece_behind(mesh,{900,0,0},{-1,0,0}).index.empty());
    CHECK_EQ(beam::piece_behind(mesh,{0,0,0},{-1,0,0}).index.size(),3u);
}

TEST(me_beam_room_is_the_one_under_the_lamp) {
    // A lamp above the ceiling lights the wall x = 600. Most of its cone is behind that wall.
    const auto r = box({0,0,0},{600,400,300});
    const beam::V3 lamp{560,200,310}, end{700,200,100}, middle{630,200,205};
    const auto at = r.entry(lamp,end);
    CHECK(at[0] > 560 && at[0] < 575 && at[2] < 299.5f && at[2] > 290);
    CHECK_NEAR(r.around({640,200,190},at)[1],-40,1e-2f);
    CHECK(r.around({640,200,190},middle)[1] > 200);  // the middle is in the void behind the wall
    // A lamp that already hangs in the room.
    const auto same = r.entry({300,200,200},end);
    CHECK_NEAR(same[0],300,1e-3f);
    CHECK_NEAR(same[2],200,1e-3f);
}

TEST(me_beam_measured_room_gives_the_depth_behind_the_beam) {
    // In a box the eye ray leaves through a wall that the six distances describe exactly, so
    // the pixel program finds the depth of that wall without reading the depth of the scene.
    const beam::V3 lo{0,0,0}, hi{600,400,300};
    const auto rooms = box(lo,hi);
    beam::Dice dice;
    auto inside = [&] { return beam::V3{20+560*dice(),20+360*dice(),20+260*dice()}; };
    for (int n=0;n<200;++n) {
        const auto eye = inside(), at = inside();
        const beam::V3 ray{at[0]-eye[0],at[1]-eye[1],at[2]-eye[2]};
        float leave = INFINITY;
        for (int k=0;k<3;++k) if (std::abs(ray[k]) > 1)
            leave = std::min(leave,((ray[k] > 0 ? hi[k] : lo[k])-eye[k])/ray[k]);
        beam::Corner c;
        c.room = rooms.around(at);
        const float depth = 500;  // any scale along the ray
        CHECK_NEAR(beam::gap(beam::room_ahead(c,ray),ray,depth),(leave-1)*depth,.01f*leave*depth+1);
    }
}

TEST(me_beam_has_a_soft_rim_and_adds_linear_light) {
    // At the rim of a cone the normal is square to the eye: the round spot is dark there.
    const beam::Light l;
    auto spot = [](int layer, float u, float v) {
        if (!layer) return 1.f;
        const float r = std::sqrt((u-.5f)*(u-.5f)+(v-.5f)*(v-.5f))/.36f;
        return std::max(0.f,1-r);
    };
    beam::Pixel p;
    p.v = .5f; p.depth = 600; p.gap = 1000;
    p.view = {0,0,1};
    CHECK_NEAR(beam::shade(l,p,spot),1,1e-4f);
    p.view = {1,0,.02f};
    CHECK(beam::shade(l,p,spot) < .05f);
    // It dies out against the wall behind it and close to the eye.
    p.view = {0,0,1};
    p.gap = 125;
    CHECK_NEAR(beam::shade(l,p,spot),.5f,1e-3f);
    p.gap = 1000; p.depth = beam::near_plane;
    CHECK_NEAR(beam::shade(l,p,spot),0,1e-6f);

    // No light, no change, for every value that the frame can hold.
    for (int code=0;code<256;++code) CHECK_EQ(int(beam::add(code/255.f,0)*255+.5f),code);
    for (float x : {.0f,.05f,.2f,.45f,.8f}) {
        CHECK_NEAR(beam::decode(beam::encode(x)),x,1e-5f);
        CHECK_NEAR(beam::decode(beam::add(beam::encode(x),.1f)),x+.1f,1e-5f);
    }
}

TEST(me_beam_texture_keeps_both_layers) {
    beam::Dice dice;
    TextureData soft;
    soft.format = TextureFormat::A8R8G8B8;
    TextureMip mip;
    mip.width = mip.height = 32;
    for (int y=0;y<32;++y) for (int x=0;x<32;++x) {
        const uint8_t across = uint8_t(255*x/31), down = uint8_t(255*y/31);
        mip.data.insert(mip.data.end(),{0,down,across,255});  // B G R A
    }
    soft.mips.push_back(mip);
    const ads::Plane plane(soft);
    const auto t = beam::pack_layers(plane,0,&plane,1);
    CHECK(t.format == TextureFormat::DXT5 && !t.srgb);
    CHECK_EQ(t.mips.size(),4u);
    const ads::Plane back(t);
    for (int y=0;y<32;++y) for (int x=0;x<32;++x) {
        CHECK_NEAR(back.at(x,y,1),x/31.f,.03f);
        CHECK_NEAR(back.at(x,y,3),y/31.f,.02f);
    }
}
