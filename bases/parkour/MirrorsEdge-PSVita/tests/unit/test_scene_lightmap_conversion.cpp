// Exercise the production converter rather than a second implementation of
// its UV math. Renaming its CLI keeps the helpers private to this test TU.
#define main amr_meshes_cli_for_test
#include "../../src/host/amr_meshes.cpp"
#undef main
#include "vita/scene_file.h"
#include "test.h"
#include <array>
#include <cmath>
#include <fstream>
#include <iterator>
#include <set>
#include <unistd.h>

TEST(scene_lightmap_component_charts_share_batch) {
    Scene scene;
    SlotTable slots;
    MaterialInfo material;
    material.name = "synthetic";
    RenderMesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].pos = {1, 2, 3};
    mesh.vertices[1].pos = {2, 2, 3};
    mesh.vertices[2].pos = {1, 3, 3};
    for (auto& v : mesh.vertices) { v.u=.25f; v.v=.75f; v.u2=.5f; v.v2=.25f; }
    mesh.indices = {0, 1, 2};
    RenderSection section;
    section.index_count=3;
    float matrix[16] = {}; for (int k=0;k<4;++k) matrix[5*k]=1;
    LightMapBinding first, second;
    first.uv_scale[0]=.25f; first.uv_scale[1]=.5f;
    first.uv_bias[0]=.125f; first.uv_bias[1]=.25f;
    second.uv_scale[0]=.5f; second.uv_scale[1]=.25f;
    second.uv_bias[0]=.5f; second.uv_bias[1]=.625f;
    auto& a=get_slot(&slots,&scene,material,"atlas","synthetic",0,0);
    CHECK(add_mesh_section(&a,&scene,mesh,section,matrix,{1,1,1},0,&first));
    auto& b=get_slot(&slots,&scene,material,"atlas","synthetic",0,0);
    CHECK(&a==&b);
    CHECK(add_mesh_section(&b,&scene,mesh,section,matrix,{1,1,1},0,&second));
    CHECK_EQ(b.verts.size(),6u);
    CHECK_NEAR(b.verts[0].u2,.25f,1e-7);
    CHECK_NEAR(b.verts[0].v2,.375f,1e-7);
    CHECK_NEAR(b.verts[3].u2,.75f,1e-7);
    CHECK_NEAR(b.verts[3].v2,.6875f,1e-7);
    for(int k=0;k<3;++k) {
        CHECK_NEAR(b.verts[k].u,b.verts[k+3].u,0);
        CHECK_NEAR(b.verts[k].v,b.verts[k+3].v,0);
        CHECK_NEAR(b.verts[k].pos.x,b.verts[k+3].pos.x,0);
        CHECK_NEAR(b.verts[k].pos.y,b.verts[k+3].pos.y,0);
        CHECK_NEAR(b.verts[k].pos.z,b.verts[k+3].pos.z,0);
    }
    flush_slot(&b,&scene);
    CHECK_EQ(scene.draws.size(),1u);
    CHECK_EQ(scene.draws[0].binding,-1);
    CHECK_EQ(scene.draws[0].lightmap,0);
}

TEST(scene_lightmap_unlit_and_bound_paths_roundtrip) {
    Scene scene;
    SlotTable slots;
    MaterialInfo material; material.name="synthetic";
    RenderMesh mesh; mesh.vertices.resize(3); mesh.indices={0,1,2};
    mesh.vertices[0].pos={1,2,3}; mesh.vertices[1].pos={2,2,3}; mesh.vertices[2].pos={1,3,3};
    for(auto& v:mesh.vertices) {v.u=.25f;v.v=.75f;v.u2=.5f;v.v2=.25f;}
    RenderSection section; section.index_count=3;
    float matrix[16]={}; for(int k=0;k<4;++k)matrix[5*k]=1;
    matrix[12]=100; matrix[13]=200; matrix[14]=300;
    auto& unlit=get_slot(&slots,&scene,material,"atlas","unlit",0,-1);
    CHECK(add_mesh_section(&unlit,&scene,mesh,section,matrix,{2,3,4},0,nullptr));
    CHECK_NEAR(unlit.verts[0].u2,.5,0); CHECK_NEAR(unlit.verts[0].v2,.25,0);
    CHECK_NEAR(unlit.verts[0].pos.x,102,0); CHECK_NEAR(unlit.verts[0].pos.y,206,0);
    CHECK_NEAR(unlit.verts[0].pos.z,312,0);
    flush_slot(&unlit,&scene);
    LightMapBinding lm; lm.uv_scale[0]=.25f;lm.uv_scale[1]=.5f;lm.uv_bias[0]=.125f;lm.uv_bias[1]=.25f;
    auto& bound=get_slot(&slots,&scene,material,"atlas","bound",0,0,0);
    CHECK(add_mesh_section(&bound,&scene,mesh,section,matrix,{2,3,4},0,&lm));
    flush_slot(&bound,&scene);
    SceneBinding binding; binding.actor="actor";binding.component="component";binding.level="level";
    for(int k=0;k<4;++k)binding.baked_actor[5*k]=1;
    scene.bindings.push_back(binding);
    scene.lightmaps.emplace_back(); scene.lightmaps[0].texture="atlas";
    char path[]="/tmp/amr-lightmap-roundtrip-XXXXXX";
    int fd=mkstemp(path); CHECK(fd>=0); if(fd<0)return; close(fd);
    std::string error;
    CHECK(write_scene_file(&scene,path,&error));
    vita::SceneData decoded; CHECK(vita::load_scene_file(path,&decoded,&error)); unlink(path);
    CHECK_EQ(decoded.draws.size(),2u); CHECK_EQ(decoded.bindings.size(),1u);
    CHECK_EQ(decoded.draws[0].binding_index,-1); CHECK_EQ(decoded.draws[1].binding_index,0);
    CHECK_NEAR(half_to_float(decoded.vertices[0].u2),.5,0);
    CHECK_NEAR(half_to_float(decoded.vertices[3].u2),.25,0);
    CHECK_NEAR(half_to_float(decoded.vertices[3].v2),.375,0);
    CHECK_NEAR(decoded.vertices[0].x,decoded.vertices[3].x,0);
    CHECK_EQ(decoded.indices[0],decoded.indices[3]);
}

TEST(scene_lightmap_cooked_components_end_to_end) {
    const char* package_env=std::getenv("AMR_PACKAGE_DIR");
    const char* texture_env=std::getenv("AMR_TEXTURE_DIR");
    const char* baseline_env=std::getenv("AMR_LIGHTMAP_BASELINE");
    CHECK(package_env && texture_env && baseline_env);
    if(!package_env||!texture_env||!baseline_env)return;
    std::string dir=package_env,error;
    char output[]="/tmp/amr-cooked-lightmap-XXXXXX";
    const char* candidate=std::getenv("AMR_CONVERTED_SCENE");
    if(!candidate) {
        char* made=mkdtemp(output); CHECK(made); if(!made)return;
    }
    const std::string scene_path=candidate?candidate:std::string(output)+"/Chapter1_L1.vsc";
    if(!candidate) {
        std::vector<std::string> args={"amr_meshes","--packages",dir,"--textures",texture_env,
            "--scene",output,"--no-obj","--no-render"};
        std::vector<char*> argv;for(auto& a:args)argv.push_back(a.data());
        CHECK_EQ(amr_meshes_cli_for_test(int(argv.size()),argv.data()),0);
    }
    // Both files are cooked without FP contraction. Compare the entire VSC,
    // including the positions, without remapping vertices or rounding away ULPs.
    {
        std::ifstream actual(scene_path, std::ios::binary);
        std::ifstream expected(baseline_env, std::ios::binary);
        CHECK(actual && expected);
        if(actual && expected) {
            CHECK(std::equal(std::istreambuf_iterator<char>(actual), {},
                             std::istreambuf_iterator<char>(expected), {}));
        }
    }
    vita::SceneData converted;
    const bool loaded=vita::load_scene_file(scene_path,&converted,&error);
    if(!candidate) {unlink(scene_path.c_str());rmdir(output);}
    CHECK(loaded);if(!loaded)return;
    // Every BSP node draw must carry a cooked lightmap binding.
    size_t bsp=0;
    for(const auto& d:converted.draws) if(d.flags & 1) {
        ++bsp;
        CHECK(d.lightmap_index >= 0);
    }
    CHECK(bsp > 0u);
    Linker lk;
    for(const char* n:kBasePackages) {auto p=Package::load_file(dir+"/"+n+".upk",&error);CHECK(p);if(!p)return;lk.add_package(std::move(p));}
    for(const char* n:{"Chapter1_L1_P","Chapter1_L1_Doctor_Ins"}) {
        auto p=Package::load_file(dir+"/"+n+".upk",&error);CHECK(p);if(!p)return;lk.add_package(std::move(p));
    }
    lk.link();CHECK(instantiate_all(lk,nullptr));
    // Every cooked directional scale must survive batching, including values
    // shared by the same two atlas names. This fails the old colour-only key.
    size_t checked_scales=0;
    for(Object* o:lk.objects()) if(o && class_named(o,"StaticMeshComponent") && o->package &&
                                 o->package->name()=="Chapter1_L1_Doctor_Ins") {
        LightMapBinding binding;
        if(!read_static_mesh_component_lightmap(lk,o,&binding,&error)||!binding.valid)continue;
        bool found=false;
        for(const auto& lm:converted.lightmaps)
            if(std::memcmp(lm.color_scale,binding.color_scale,sizeof binding.color_scale)==0 &&
               std::memcmp(lm.directional_scale,binding.directional_scale,sizeof binding.directional_scale)==0)
                found=true;
        CHECK(found);++checked_scales;
    }
    CHECK_EQ(checked_scales,242u);
    Object* collection=lk.find("Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel.StaticMeshCollectionActor_13");
    CHECK(collection);if(!collection)return;
    ScriptArray* components=prop_array(collection,"StaticMeshComponents");
    std::vector<float> matrices;CHECK(collision_collection_matrices(collection,&matrices)>0);
    CHECK(components && components->data);if(!components||!components->data)return;
    LightMapBinding bindings[2];unsigned total_checked=0;
    const char* wanted[]={"StaticMeshActor_0_SMC","StaticMeshActor_110_SMC"};
    for(int fixture=0;fixture<2;++fixture) {
        Object* component=lk.find(collection->path()+"."+wanted[fixture]);CHECK(component);if(!component)return;
        CHECK(read_static_mesh_component_lightmap(lk,component,&bindings[fixture],&error));
        auto& lm=bindings[fixture];CHECK(lm.valid);
        int ci=-1;auto** objects=static_cast<Object**>(components->data);
        for(int i=0;i<components->num;++i)if(objects[i]==component)ci=i;
        CHECK(ci>=0);if(ci<0)return;
        RenderMesh mesh;CHECK(load_static_mesh(lk,prop_object(component,"StaticMesh"),&mesh,&error));
        const Vec3 scale=prop_vec(component,"Scale3D",v3(1,1,1));
        unsigned checked=0;
        for(const auto& vertex:mesh.vertices) {
            const Vec3 world=transform_point(matrices.data()+ci*16,scale,vertex.pos);
            const float eu=half_to_float(float_to_half(vertex.u2*lm.uv_scale[0]+lm.uv_bias[0]));
            const float ev=half_to_float(float_to_half(vertex.v2*lm.uv_scale[1]+lm.uv_bias[1]));
            bool found=false,correct=false;
            for(const auto& v:converted.vertices) if(std::fabs(v.x-world.x)<.001 &&
                std::fabs(v.y-world.y)<.001 && std::fabs(v.z-world.z)<.001 &&
                v.u==float_to_half(vertex.u) && v.v==float_to_half(vertex.v)) {
                found=true;correct|=v.u2==float_to_half(eu)&&v.v2==float_to_half(ev);
            }
            CHECK(found);CHECK(correct);++checked;
        }
        total_checked+=checked;
        std::printf("    cooked chart %s checked %u vertices, scale %.9f %.9f bias %.9f %.9f\n",wanted[fixture],checked,lm.uv_scale[0],lm.uv_scale[1],lm.uv_bias[0],lm.uv_bias[1]);
    }
    CHECK(bindings[0].color==bindings[1].color);
    for(int k=0;k<3;++k)CHECK_NEAR(bindings[0].color_scale[k],bindings[1].color_scale[k],0);
    CHECK(bindings[0].uv_scale[0]!=bindings[1].uv_scale[0]);
    CHECK(bindings[0].uv_bias[0]!=bindings[1].uv_bias[0]);
    CHECK(total_checked>0);
}

TEST(lightmap_directional_coefficients_are_unsigned_and_scaled) {
    const float color[3] = {1,1,1};
    const float zero[3] = {0,0,0}, unit[3] = {1,1,1}, scale[3] = {3,6,9};
    const float red[3] = {1,0,0};
    CHECK_NEAR(vita::flat_directional_light(zero,scale),0,0);
    CHECK_NEAR(vita::flat_directional_light(unit,unit),1,1e-7);
    CHECK_NEAR(vita::flat_directional_light(red,scale),1,1e-7);
    CHECK_NEAR(vita::flat_directional_light(color,scale),6,1e-7);
}
TEST(lightmap_xbox_transfer_anchors_and_monotonicity) {
    CHECK_NEAR(vita::xbox_gamma_to_linear(0),0,0);
    CHECK_NEAR(vita::xbox_gamma_to_linear(1),1,0);
    CHECK_NEAR(vita::xbox_gamma_to_linear(64.0f/255),64.0f/1023,1e-7);
    CHECK_NEAR(vita::xbox_gamma_to_linear(96.0f/255),128.0f/1023,1e-7);
    CHECK_NEAR(vita::xbox_gamma_to_linear(192.0f/255),516.0f/1023,1e-7);
    float last=-1;
    for (int i=0;i<256;++i) {
        const float x=i/255.0f, linear=vita::xbox_gamma_to_linear(x);
        CHECK(linear>=last); last=linear;
        CHECK_NEAR(vita::xbox_linear_to_gamma(linear),x,1.01/255);
    }
    CHECK_NEAR(vita::xbox_linear_to_gamma(0),0,0);
    CHECK_NEAR(vita::xbox_linear_to_gamma(1),1,0);
    CHECK_NEAR(vita::xbox_linear_to_gamma(8),1,0); // display clamps, not a tone map
}

TEST(lightmap_preview_sampler_filters_at_texel_centres) {
    Image im; im.w=im.h=2;
    im.rgba={255,0,0,255, 0,255,0,255, 0,0,255,255, 0,0,0,255};
    std::vector<Image> images{im};float c[4];
    sample_image(images,0,.25f,.25f,c,true);
    CHECK_NEAR(c[0],1,0); CHECK_NEAR(c[1],0,0);
    sample_image(images,0,.5f,.5f,c,true);
    for(int k=0;k<3;++k)CHECK_NEAR(c[k],.25f,1e-7);
    CHECK_NEAR(c[3],1,0);
    sample_image(images,0,1.25f,-.75f,c,true);
    CHECK_NEAR(c[0],1,0);CHECK_NEAR(c[2],0,0);
    sample_image(images,0,.5f,.5f,c,false);
    CHECK_NEAR(c[0],0,0);CHECK_NEAR(c[1],0,0);CHECK_NEAR(c[2],0,0);
}

TEST(lightmap_batch_preserves_float_scales_and_draw_ownership) {
    vita::SceneData input;input.materials.resize(1);input.materials[0].texture_index=0;
    input.lightmaps.resize(2);
    for(auto& lm:input.lightmaps){lm.texture_index=1;lm.directional_texture_index=2;}
    input.lightmaps[0].color_scale[0]=.123456789f;
    input.lightmaps[1].color_scale[0]=.987654321f;
    input.lightmaps[1].directional_scale[2]=13.095625877f;
    for(int j=0;j<2;++j) {
        vita::SceneDraw d;d.first_vertex=j*3;d.first_index=j*3;
        d.vertex_count=d.index_count=3;d.material_index=0;d.lightmap_index=j;
        input.draws.push_back(d);
        for(int k=0;k<3;++k){vita::SceneVertex v;v.x=float(j*3+k);input.vertices.push_back(v);input.indices.push_back(k);}
    }
    vita::SceneData out;std::vector<vita::SceneLightScale> scales;std::string error;
    CHECK(vita::batch_lit_scene(input,&out,&scales,&error));
    CHECK_EQ(out.draws.size(),1u);CHECK_EQ(out.vertices.size(),6u);
    CHECK_NEAR(scales[0].color[0],input.lightmaps[0].color_scale[0],0);
    CHECK_NEAR(scales[3].color[0],input.lightmaps[1].color_scale[0],0);
    CHECK_NEAR(scales[3].direction[2],input.lightmaps[1].directional_scale[2]/3,0);
    CHECK_EQ(out.indices[3],3);CHECK_EQ(out.indices[5],5);
    input.draws[1].binding_index=0;
    CHECK(vita::batch_lit_scene(input,&out,&scales,&error));CHECK_EQ(out.draws.size(),2u);
    input.draws[1].binding_index=-1;input.lightmaps[1].texture_index=3;
    CHECK(vita::batch_lit_scene(input,&out,&scales,&error));CHECK_EQ(out.draws.size(),2u);
    input.lightmaps[1].texture_index=1;input.materials[0].flags=vita::kMaterialTranslucent;
    CHECK(vita::batch_lit_scene(input,&out,&scales,&error));CHECK_EQ(out.draws.size(),2u);
    input.indices[3]=3;CHECK(!vita::batch_lit_scene(input,&out,&scales,&error));
    CHECK_EQ(out.draws.size(),2u); // failure is transactional
}
TEST(lightmap_batch_caps_local_indices) {
    vita::SceneData input;input.vertices.resize(65538);input.indices={0,1,65534,0,1,2};
    vita::SceneDraw a;a.vertex_count=65535;a.index_count=3;
    vita::SceneDraw b;b.first_vertex=65535;b.first_index=3;b.vertex_count=b.index_count=3;
    input.draws={a,b};vita::SceneData out;std::vector<vita::SceneLightScale> scales;std::string error;
    CHECK(vita::batch_lit_scene(input,&out,&scales,&error));CHECK_EQ(out.draws.size(),2u);
    CHECK_EQ(out.indices[2],65534);CHECK_EQ(out.indices[5],2);
}
TEST(lightmap_cost_transfer_error_bounds) {
    double worst_decode=0,worst_encode=0;
    for(int i=0;i<=1048576;++i) {
        float x=float(i)/1048576;
        worst_decode=std::max(worst_decode,double(std::fabs(vita::xbox_gamma_to_linear_fast(x)-vita::xbox_gamma_to_linear(x))));
        worst_encode=std::max(worst_encode,double(std::fabs(vita::xbox_linear_to_gamma_fast(x)-vita::xbox_linear_to_gamma(x))));
    }
    std::printf("    transfer maxima decode %.9f encode %.9f\n",worst_decode,worst_encode);
    CHECK(worst_decode<=2.01/1023);CHECK(worst_encode<=1.01/255);
}
TEST(lightmap_cooked_upload_batch_retains_every_triangle_and_scale) {
    const char* p=std::getenv("AMR_COST_SCENE");
    std::string generated;
    if(!p) {
        const char* packages=std::getenv("AMR_PACKAGE_DIR");
        const char* textures=std::getenv("AMR_TEXTURE_DIR");
        CHECK(packages && textures);if(!packages||!textures)return;
        char temp[]="/tmp/amr-cost-scene-XXXXXX";const char* dir=mkdtemp(temp);
        CHECK(dir);if(!dir)return;
        std::vector<std::string> args={"amr_meshes","--packages",packages,"--textures",textures,
            "--scene",dir,"--no-obj","--no-render"};
        std::vector<char*> argv;for(auto& a:args)argv.push_back(a.data());
        CHECK_EQ(amr_meshes_cli_for_test(int(argv.size()),argv.data()),0);
        generated=std::string(dir)+"/Chapter1_L1.vsc";p=generated.c_str();
    }
    vita::SceneData input,out;std::string err;std::vector<vita::SceneLightScale> scales;
    CHECK(vita::load_scene_file(p,&input,&err));
    CHECK(vita::batch_lit_scene(input,&out,&scales,&err));
    // 150 coefficient draw entries before the BSP surfaces joined the lightmap
    // table; the 48 BSP surface entries make 198, and batching still submits
    // the same 83 draws because each keeps its own chart identity.
    CHECK_EQ(input.draws.size(),198u);CHECK_EQ(out.draws.size(),83u);
    CHECK_EQ(out.vertices.size(),input.vertices.size());CHECK_EQ(out.indices.size(),input.indices.size());
    auto canonical=[&](const vita::SceneData& scene,const std::vector<vita::SceneLightScale>* stream) {
        std::vector<std::string> triangles;
        for(const auto& d:scene.draws)for(uint32_t i=0;i<d.index_count;i+=3) {
            const auto& m=scene.materials.at(size_t(d.material_index));
            const auto* lm=d.lightmap_index<0?nullptr:&scene.lightmaps[size_t(d.lightmap_index)];
            std::string sig=std::to_string(m.texture_index)+"|"+std::to_string(m.flags)+"|"+
                std::to_string(d.binding_index)+"|"+std::to_string(d.flags)+"|"+
                std::to_string(lm?lm->texture_index:-1)+"|"+std::to_string(lm?lm->directional_texture_index:-1)+"|";
            for(uint32_t k=0;k<3;++k) {
                size_t vi=d.first_vertex+scene.indices[d.first_index+i+k];
                sig.append(reinterpret_cast<const char*>(&scene.vertices[vi]),sizeof(vita::SceneVertex));
                vita::SceneLightScale s;
                if(stream)s=stream->at(vi);
                else if(lm)for(int n=0;n<3;++n){s.color[n]=lm->color_scale[n];if(lm->directional_texture_index>=0)s.direction[n]=lm->directional_scale[n]/3;}
                sig.append(reinterpret_cast<const char*>(&s),sizeof s);
            }
            triangles.push_back(sig);
        }
        std::sort(triangles.begin(),triangles.end());return triangles;
    };
    CHECK(canonical(input,nullptr)==canonical(out,&scales));
    std::printf("    batching %zu -> %zu draws; %zu vertices / %zu triangles bit-exact with scales\n",input.draws.size(),out.draws.size(),out.vertices.size(),out.indices.size()/3);
}

namespace {
TextureData bake_fixture_texture(const std::string& name,bool gradient,bool direction) {
    TextureData t;t.name=name;t.format=TextureFormat::RGBA16F;t.width=t.height=4;
    TextureMip m;m.width=m.height=4;m.data.resize(4*4*8);
    for(int y=0;y<4;++y)for(int x=0;x<4;++x)for(int k=0;k<4;++k) {
        float v=k==3?1:gradient?float(x>=1):direction?.25f:.5f;
        uint16_t h=float_to_half(v);size_t at=(size_t(y)*4+x)*8+k*2;m.data[at]=uint8_t(h);m.data[at+1]=uint8_t(h>>8);
    }
    t.mips.push_back(std::move(m));return t;
}
float baked_sample(const IrradianceBake& bake,size_t chart,float u,float v,int channel=0) {
    const auto& p=bake.placements.at(chart);const auto& tex=bake.pages.at(size_t(p.page));
    Image image;image.w=tex.mips[0].width;image.h=tex.mips[0].height;
    std::string err;decode_texture_mip_float(tex.mips[0],tex.format,&image.hdr,&err);image.rgba.resize(image.hdr.size());
    float sample[4];sample_image({image},0,u*p.scale[0]+p.bias[0],v*p.scale[1]+p.bias[1],sample,true);return sample[channel];
}
}
TEST(irradiance_bake_keeps_shared_footprints_and_gutters_private) {
    char path[]="/tmp/amr-bake-private-XXXXXX";const char* dir=mkdtemp(path);CHECK(dir);if(!dir)return;
    std::string error;auto color=bake_fixture_texture("c",false,false),direction=bake_fixture_texture("d",false,true);
    CHECK(write_vita_texture(color,std::string(dir)+"/c.vtex",&error));CHECK(write_vita_texture(direction,std::string(dir)+"/d.vtex",&error));
    IrradianceChart a;a.color_texture="c";a.direction_texture="d";
    for(int k=0;k<2;++k){a.min_uv[k]=.125f;a.max_uv[k]=.625f;}
    for(int k=0;k<3;++k)a.direction_scale[k]=3;
    auto b=a;for(int k=0;k<3;++k){b.direction_scale[k]=6;b.color_scale[k]=2;}
    IrradianceBake out;CHECK(bake_irradiance({a,b},dir,"synthetic",1,&out,&error));
    CHECK_EQ(out.pages.size(),1u);CHECK(out.shared_source_texels>0);CHECK(out.different_scale_shared_texels>0);
    CHECK_NEAR(baked_sample(out,0,.25f,.25f),.375,1e-6);
    CHECK_NEAR(baked_sample(out,1,.25f,.25f),1.5,1e-6);
    CHECK(out.placements[0].bias[0]!=out.placements[1].bias[0] || out.placements[0].bias[1]!=out.placements[1].bias[1]);
    CHECK_NEAR(baked_sample(out,0,.125f,.125f),.375,1e-6);
    // Sample the private duplicated gutter, beyond the source chart's minimum.
    CHECK_NEAR(baked_sample(out,0,0,0),.375,1e-6);
    CHECK_NEAR(baked_sample(out,1,0,0),1.5,1e-6);
    CHECK(out.pages[0].format==TextureFormat::RGB9E5);CHECK(!out.pages[0].srgb);
    CHECK(out.output_bytes==out.pages[0].mips[0].data.size());
    IrradianceBake half;
    CHECK(bake_irradiance({a,b},dir,"half",1,&half,&error,2));
    CHECK(half.output_bytes < out.output_bytes);
    CHECK_NEAR(baked_sample(half,0,.25f,.25f),.375,1e-6);
    CHECK_NEAR(baked_sample(half,1,.25f,.25f),1.5,1e-6);
    CHECK(!bake_irradiance({a},dir,"bad_divisor",1,&half,&error,3));
    CHECK(!bake_irradiance({a},dir,"bad_factor",0,&out,&error));
}
TEST(irradiance_bake_supersampling_controls_product_filter_error) {
    char path[]="/tmp/amr-bake-filter-XXXXXX";const char* dir=mkdtemp(path);CHECK(dir);if(!dir)return;
    std::string error;auto c=bake_fixture_texture("c",true,false),d=bake_fixture_texture("d",true,true);
    CHECK(write_vita_texture(c,std::string(dir)+"/c.vtex",&error));CHECK(write_vita_texture(d,std::string(dir)+"/d.vtex",&error));
    IrradianceChart chart;chart.color_texture="c";chart.direction_texture="d";
    for(int k=0;k<2;++k){chart.min_uv[k]=.125f;chart.max_uv[k]=.375f;}
    IrradianceBake one,two;
    CHECK(bake_irradiance({chart},dir,"one",1,&one,&error));CHECK_NEAR(baked_sample(one,0,.25f,.25f),.5,1e-6);
    CHECK(bake_irradiance({chart},dir,"two",2,&two,&error));CHECK_NEAR(baked_sample(two,0,.25f,.25f),.25,1e-6);
}
TEST(irradiance_upload_remaps_uvs_as_float32_without_scale_stream) {
    vita::SceneData scene;scene.flags=vita::kSceneBakedIrradiance;
    scene.vertices.resize(6);scene.indices={0,1,2,0,1,2};scene.materials.resize(1);scene.lightmaps.resize(2);
    for(auto& lm:scene.lightmaps){lm.flags=2;lm.texture_index=1;lm.uv_scale[0]=2;lm.uv_scale[1]=.5f;}
    scene.lightmaps[1].uv_bias[0]=.125f;
    for(auto& v:scene.vertices){v.u2=float_to_half(.333251953125f);v.v2=float_to_half(.75f);}
    for(int i=0;i<2;++i){vita::SceneDraw d;d.first_vertex=d.first_index=i*3;d.vertex_count=d.index_count=3;d.material_index=0;d.lightmap_index=i;scene.draws.push_back(d);}
    vita::SceneData out;std::string error;CHECK(vita::batch_irradiance_scene(scene,&out,&error));CHECK_EQ(out.draws.size(),1u);
    float u,v;vita::irradiance_vertex_uv(out.vertices[0],&u,&v);CHECK_NEAR(u,.66650390625,0);CHECK_NEAR(v,.375,0);
    vita::irradiance_vertex_uv(out.vertices[3],&u,&v);CHECK_NEAR(u,.79150390625,0);
    CHECK((out.flags&vita::kSceneGpuIrradianceUv)!=0);
    CHECK(!vita::batch_irradiance_scene(out,&scene,&error)); // no double remap
    scene.flags=0;CHECK(!vita::batch_irradiance_scene(scene,&out,&error));
}

TEST(irradiance_cooked_scene_preserves_geometry_and_upload_uvs) {
    const char* candidate=std::getenv("AMR_IRRADIANCE_SCENE");
    const char* source=std::getenv("AMR_COST_SCENE");
    std::string generated;
    if(!candidate) {
        const char* packages=std::getenv("AMR_PACKAGE_DIR"),*textures=std::getenv("AMR_TEXTURE_DIR");
        CHECK(packages && textures);if(!packages||!textures)return;
        char temp[]="/tmp/amr-irradiance-data-XXXXXX";const char* dir=mkdtemp(temp);CHECK(dir);if(!dir)return;
        std::vector<std::string> args={"amr_meshes","--packages",packages,"--textures",textures,
            "--scene",dir,"--no-obj","--no-render","--bake-irradiance"};
        std::vector<char*> argv;for(auto& a:args)argv.push_back(a.data());
        CHECK_EQ(amr_meshes_cli_for_test(int(argv.size()),argv.data()),0);
        generated=std::string(dir)+"/Chapter1_L1.vsc";candidate=generated.c_str();
    }
    vita::SceneData baked,gpu;std::string error;
    CHECK(vita::load_scene_file(candidate,&baked,&error));CHECK(baked.flags&vita::kSceneBakedIrradiance);
    for(const auto& name:baked.textures) {
        CHECK(name.find("NormalizedAverageColor")==std::string::npos);
        CHECK(name.find("DirectionalMaxComponent")==std::string::npos);
    }
    CHECK(vita::batch_irradiance_scene(baked,&gpu,&error));CHECK_EQ(gpu.draws.size(),78u);
    CHECK_EQ(gpu.vertices.size(),106318u);CHECK_EQ(gpu.indices.size()/3,108887u);
    size_t checked=0;
    for(const auto& draw:baked.draws)if(draw.lightmap_index>=0) {
        const auto& lm=baked.lightmaps[size_t(draw.lightmap_index)];CHECK(lm.flags&2);CHECK_EQ(lm.directional_texture_index,-1);
        for(uint32_t j=0;j<draw.vertex_count;++j) {
            const auto& v=baked.vertices[draw.first_vertex+j];
            float u=half_to_float(v.u2)*lm.uv_scale[0]+lm.uv_bias[0];
            float w=half_to_float(v.v2)*lm.uv_scale[1]+lm.uv_bias[1];
            CHECK(u>0 && u<1 && w>0 && w<1);++checked;
        }
    }
    CHECK(checked>100000);
    if(source) {
        vita::SceneData original;CHECK(vita::load_scene_file(source,&original,&error));
        auto triangles=[](const vita::SceneData& scene) {
            std::vector<std::string> out;
            for(const auto& draw:scene.draws)for(uint32_t j=0;j<draw.index_count;j+=3) {
                const auto& m=scene.materials[size_t(draw.material_index)];
                std::string sig=scene.textures[size_t(m.texture_index)]+"|"+std::to_string(m.flags)+"|"+std::to_string(draw.binding_index)+"|"+std::to_string(draw.flags)+"|";
                for(uint32_t k=0;k<3;++k) {
                    const auto& v=scene.vertices[draw.first_vertex+scene.indices[draw.first_index+j+k]];
                    sig.append(reinterpret_cast<const char*>(&v),sizeof v);
                }
                out.push_back(sig);
            }
            std::sort(out.begin(),out.end());return out;
        };
        CHECK(triangles(original)==triangles(baked));
    }
    std::printf("    irradiance upload %zu -> %zu draws; %zu source UVs validated; no scale stream\n",baked.draws.size(),gpu.draws.size(),checked);
}

TEST(scene_mirrored_transform_preserves_front_faces_and_batch) {
    // Collection matrices may contain a reflection; standalone actor/component
    // scale may cancel or introduce one. Test their composed parity, not axes.
    RenderMesh mesh; mesh.vertices.resize(3); mesh.indices={0,1,2};
    mesh.vertices[0].pos={0,0,0}; mesh.vertices[1].pos={1,0,0}; mesh.vertices[2].pos={0,1,0};
    RenderSection section; section.index_count=3;
    for (int reflected_matrix : {0,1}) for (float xscale : {-2.f,2.f}) {
        float m[16]={}; for(int k=0;k<4;++k)m[k*5]=1;
        m[0]=reflected_matrix?-1.f:1.f; m[12]=123;
        Scene scene; SlotTable slots; MaterialInfo info; info.name="parity";
        auto& slot=get_slot(&slots,&scene,info,"texture","parity",0);
        CHECK(add_mesh_section(&slot,&scene,mesh,section,m,{xscale,3,4},0,nullptr));
        Vec3 a=slot.verts[slot.idx[0]].pos,b=slot.verts[slot.idx[1]].pos,c=slot.verts[slot.idx[2]].pos;
        CHECK(cross(sub(b,a),sub(c,a)).z>0);
        CHECK_NEAR(slot.verts[1].pos.x,123+m[0]*xscale,0);
        CHECK_EQ(slot.idx[1],uint16_t(mesh_transform_determinant(m,{xscale,3,4})<0?2:1));
        CHECK(add_mesh_section(&slot,&scene,mesh,section,m,{2,3,4},0,nullptr));
        flush_slot(&slot,&scene); CHECK_EQ(scene.draws.size(),1u);
        CHECK_EQ(scene.draws[0].index_count,6u);
    }
}

TEST(scene_bsp_fan_matches_cooked_static_face_order) {
    BspMesh mesh; mesh.vertices.resize(3); mesh.indices={0,1,2};
    mesh.vertices[0].pos={0,0,0}; mesh.vertices[1].pos={1,0,0}; mesh.vertices[2].pos={0,1,0};
    BspDraw draw; draw.index_count=3;
    Scene scene; Slot slot; float uv[2]={1,1};
    CHECK(add_bsp_draw(&slot,&scene,mesh,draw,1,uv,nullptr));
    CHECK_EQ(slot.idx[0],0); CHECK_EQ(slot.idx[1],2); CHECK_EQ(slot.idx[2],1);
    CHECK_NEAR(slot.verts[1].pos.x,1,0); CHECK_NEAR(slot.verts[2].pos.y,1,0);
}

TEST(scene_bsp_lightmap_uv_uses_element_coordinate_scale_bias) {
    BspMesh mesh; mesh.vertices.resize(3); mesh.indices={0,1,2};
    mesh.vertices[0].pos={0,0,0}; mesh.vertices[1].pos={1,0,0}; mesh.vertices[2].pos={0,1,0};
    mesh.vertices[0].u2=0.25f; mesh.vertices[0].v2=0.5f;
    mesh.vertices[1].u2=0.5f;  mesh.vertices[1].v2=0.5f;
    mesh.vertices[2].u2=0.25f; mesh.vertices[2].v2=0.75f;
    BspDraw draw; draw.index_count=3;
    BspNodeLightmap bind; bind.valid=true;
    bind.uv_scale[0]=0.359375f; bind.uv_scale[1]=0.5f;
    bind.uv_bias[0]=0.0f; bind.uv_bias[1]=0.375f;
    Scene scene; Slot slot; float uv[2]={1,1};
    CHECK(add_bsp_draw(&slot,&scene,mesh,draw,1,uv,&bind));
    // slot.verts[] is in the fan order (0,2,1); the cooked group coordinate is
    // mapped once, not wrapped, by the element's CoordinateScale/Bias.
    CHECK_NEAR(slot.verts[0].u2,0.25f*0.359375f,1e-6);
    CHECK_NEAR(slot.verts[0].v2,0.5f*0.5f+0.375f,1e-6);
    CHECK_NEAR(slot.verts[1].u2,0.5f*0.359375f,1e-6);
    CHECK_NEAR(slot.verts[1].v2,0.5f*0.5f+0.375f,1e-6);
    CHECK_NEAR(slot.verts[2].u2,0.25f*0.359375f,1e-6);
    CHECK_NEAR(slot.verts[2].v2,0.75f*0.5f+0.375f,1e-6);}

TEST(irradiance_mip_gutters_keep_conflicting_charts_separate) {
    char path[]="/tmp/amr-dn-mip-XXXXXX";const char* dir=mkdtemp(path);CHECK(dir);if(!dir)return;
    std::string error;auto c=bake_fixture_texture("c",false,false);
    CHECK(write_vita_texture(c,std::string(dir)+"/c.vtex",&error));
    IrradianceChart a;a.color_texture="c";
    for(int k=0;k<2;++k){a.min_uv[k]=.125f;a.max_uv[k]=.875f;}
    auto b=a;for(int k=0;k<3;++k)b.color_scale[k]=8;
    IrradianceBake out;CHECK(bake_irradiance({a,b},dir,"mip",1,&out,&error,4,true));
    CHECK_EQ(out.pages.size(),1u);CHECK_EQ(out.pages[0].mips.size(),3u);
    size_t bytes=0;for(const auto& m:out.pages[0].mips)bytes+=m.data.size();CHECK_EQ(out.output_bytes,bytes);
    for(int level=0;level<3;++level){
        const auto& tex=out.pages[0];const auto& m=tex.mips[size_t(level)];
        Image im;im.w=m.width;im.h=m.height;im.rgba.resize(size_t(im.w)*im.h*4);
        CHECK(decode_texture_mip_float(m,tex.format,&im.hdr,&error));
        for(size_t chart=0;chart<2;++chart)for(float uv:{.125f,.5f,.875f}){
            const auto& p=out.placements[chart];float v[4];
            sample_image({im},0,uv*p.scale[0]+p.bias[0],uv*p.scale[1]+p.bias[1],v,true);
            CHECK_NEAR(v[0],chart?4.f:.5f,1e-6);
        }
    }
}

TEST(rgbm_preview_decodes_after_bilinear_filtering) {
    Image im;im.w=2;im.h=1;im.lightmap_encoding=2;
    im.rgba={255,0,0,64, 0,0,255,255};float v[4];
    sample_image({im},0,.5f,.5f,v,true);
    CHECK_NEAR(v[0],.5f*(64.f+255.f)/510.f*32.f,1e-5);
    CHECK_NEAR(v[2],v[0],1e-5);CHECK_NEAR(v[1],0,0);
}
