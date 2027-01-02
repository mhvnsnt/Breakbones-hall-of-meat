// Reuse the production host rasterizer; no console or converted-data writes.
#define main amr_meshes_cli_for_hsr_proof
#include "../src/host/amr_meshes.cpp"
#undef main
#include "vita/scene_qualification.h"
#include <fstream>
int main(int argc, char** argv) {
    if (argc != 12) { std::fprintf(stderr,"usage: hsr_census scene textures out x y z yaw pitch hfov cull(0|1) preserve(0|1)\n"); return 2; }
    vita::SceneData input, data; std::string error;
    if (!vita::load_scene_file(argv[1], &input, &error) ||
        !vita::batch_irradiance_scene(input, &data, &error, std::atoi(argv[11]) != 0)) {
        std::fprintf(stderr,"%s\n",error.c_str());return 1;
    }
    const std::string out=argv[3];std::filesystem::create_directories(out);
    const auto volume = vita::post_volume_for_scene(argv[1]);
    vita::Camera camera; camera.x=std::stof(argv[4]);camera.y=std::stof(argv[5]);camera.z=std::stof(argv[6]);
    camera.yaw=std::stof(argv[7])*float(M_PI)/180;camera.pitch=std::stof(argv[8])*float(M_PI)/180;
    camera.fov_y=vita::camera_vertical_fov(std::stof(argv[9]),960.f/544.f);
    float matrix[16];vita::camera_view_projection(camera,960.f/544.f,matrix);
    Scene scene;scene.irradiance=true;scene.indices.assign(data.indices.begin(),data.indices.end());
    auto base=[](std::string s){if(s.size()>5 && s.substr(s.size()-5)==".vtex")s.resize(s.size()-5);return s;};
    for(const auto& n:data.textures)scene.textures.push_back(base(n));
    for(const auto& m:data.materials) {
        SceneMaterial a;a.name=m.name;if(m.texture_index>=0)a.texture=scene.textures[size_t(m.texture_index)];
        a.two_sided=m.flags&vita::kMaterialTwoSided;a.masked=m.flags&vita::kMaterialMasked;
        a.translucent=m.flags&vita::kMaterialTranslucent;a.additive=m.flags&vita::kMaterialAdditive;a.modulate=m.flags&vita::kMaterialModulate;
        scene.materials.push_back(a);
    }
    for(const auto& lm:data.lightmaps) {SceneLightmap a;a.name=lm.name;if(lm.texture_index>=0)a.texture=scene.textures[size_t(lm.texture_index)];scene.lightmaps.push_back(a);}
    for(const auto& v:data.vertices) {
        RenderVertex a;a.pos={v.x,v.y,v.z};a.u=half_to_float(v.u);a.v=half_to_float(v.v);
        vita::irradiance_vertex_uv(v,&a.u2,&a.v2);scene.vertices.push_back(a);
    }
    uint64_t counts[3]{},triangles[3]{};
    std::ofstream csv(out+"/draws.csv");csv<<"draw,class,triangles,material,flags\n";
    for(size_t i=0;i<data.draws.size();++i) {
        const auto& d=data.draws[i];
        if(std::atoi(argv[10]) && !vita::scene_bounds_visible(vita::scene_draw_bounds(data,d),matrix))continue;
        const auto* m=d.material_index<0?nullptr:&data.materials[size_t(d.material_index)];unsigned f=m?m->flags:0;
        const int cls=f&(vita::kMaterialTranslucent|vita::kMaterialAdditive|vita::kMaterialModulate)?2:f&vita::kMaterialMasked?1:0;
        ++counts[cls];triangles[cls]+=d.index_count/3;
        csv<<i<<','<<cls<<','<<d.index_count/3<<','<<(m?m->name:"")<<','<<f<<'\n';
        SceneDraw a;a.first_vertex=d.first_vertex;a.vertex_count=d.vertex_count;a.first_index=d.first_index;a.index_count=d.index_count;
        a.material=d.material_index;a.lightmap=d.lightmap_index;scene.draws.push_back(a);
    }
    std::vector<Image> images(scene.textures.size());
    for(size_t t=0;t<images.size();++t)if(!load_image(argv[2],scene.textures[t],&images[t])) {std::fprintf(stderr,"missing %s\n",scene.textures[t].c_str());return 1;}
    Camera cam;cam.eye={camera.x,camera.y,camera.z};
    cam.fwd={std::cos(camera.yaw)*std::cos(camera.pitch),std::sin(camera.yaw)*std::cos(camera.pitch),std::sin(camera.pitch)};
    cam.right={-std::sin(camera.yaw),std::cos(camera.yaw),0};cam.up=cross(cam.fwd,cam.right);
    cam.width=816;cam.height=462;cam.focal=816.f*.5f/std::tan(std::stof(argv[9])*float(M_PI)/360);
    // Screen coordinates grow down; negative projected area is the GXM CW rejection convention.
    preview_cull="negative"; preview_owners=true;
    OverdrawProof proof;overdraw_proof=&proof;
    for(bool enabled:{false,true})render_view(scene,images,cam,out+(enabled?"/on.png":"/off.png"),false,false,nullptr,false,false,"post",2.2f,volume,enabled);
    std::ofstream j(out+"/census.json");
    j<<"{\"draws\":["<<counts[0]<<','<<counts[1]<<','<<counts[2]<<"],\"triangles\":["<<triangles[0]<<','<<triangles[1]<<','<<triangles[2]<<"],\"raster_samples_before_depth\":["<<proof.samples[0]<<','<<proof.samples[1]<<','<<proof.samples[2]<<"],\"masked_projected_union_pixels\":"<<std::count(proof.masked_union.begin(),proof.masked_union.end(),1)<<",\"final_owner_pixels\":["<<proof.final_pixels[0]<<','<<proof.final_pixels[1]<<','<<proof.final_pixels[2]<<"],\"pixels\":"<<816*462<<"}\n";
    // Alpha-one construction: opaque and masked carry exactly the same RGB.
    for(auto& image:images)for(size_t i=3;i<image.rgba.size();i+=4)image.rgba[i]=255;
    for(bool enabled:{false,true})render_view(scene,images,cam,out+(enabled?"/alpha1-on.png":"/alpha1-off.png"),false,false,nullptr,false,false,"post",2.2f,volume,enabled);
}
