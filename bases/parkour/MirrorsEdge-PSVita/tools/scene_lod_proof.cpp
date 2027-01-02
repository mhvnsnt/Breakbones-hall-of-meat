// Executes the shared LOD planner and the existing software rasterizer.
#define main amr_meshes_cli_for_lod_proof
#include "../src/host/amr_meshes.cpp"
#undef main
#include "vita/scene_lod.h"
#include <fstream>
int main(int argc,char**argv){
    // Keep the historical view for existing qualifications. W1's terrain
    // needs the other screen-area sign to show the ground from above.
    preview_cull = "negative";
    if (argc >= 3 && std::string(argv[argc - 2]) == "--render-cull") {
        preview_cull = argv[argc - 1];
        argc -= 2;
    }
    if ((argc != 12 && argc != 15) ||
        (preview_cull != "none" && preview_cull != "positive" && preview_cull != "negative")) {
        std::fprintf(stderr, "usage: amr_scene_lod_proof scene textures out x y z yaw pitch hfov global bias "
                             "[merge index16 extent] [--render-cull none|positive|negative]\n");
        return 2;
    }
    vita::SceneData input,mapped,baseline;vita::SceneLods lods;std::string error;
    if(!vita::load_scene_file(argv[1],&input,&error)||!vita::batch_irradiance_scene(input,&mapped,&error,true)||!vita::batch_irradiance_scene(input,&baseline,&error,!std::atoi(argv[10]))||!vita::load_scene_lods(std::string(argv[1])+".vsl",argv[1],input,&lods,&error)){std::fprintf(stderr,"%s\n",error.c_str());return 1;}
    std::string out=argv[3];std::filesystem::create_directories(out);
    vita::Camera camera;camera.x=std::stof(argv[4]);camera.y=std::stof(argv[5]);camera.z=std::stof(argv[6]);camera.yaw=std::stof(argv[7])*float(M_PI)/180;camera.pitch=std::stof(argv[8])*float(M_PI)/180;camera.fov_y=vita::camera_vertical_fov(std::stof(argv[9]),960.f/544.f);
    float matrix[16];vita::camera_view_projection(camera,960.f/544.f,matrix);
    std::vector<vita::SceneDraw> plan;std::vector<uint32_t> indices;std::vector<int> selection;std::vector<float> centers;
    std::vector<float> source_centers;for(const auto&d:input.draws){double sum[3]={};for(uint32_t j=0;j<d.vertex_count;++j){const auto&v=input.vertices[d.first_vertex+j];sum[0]+=v.x;sum[1]+=v.y;sum[2]+=v.z;}for(double x:sum)source_centers.push_back(float(x/d.vertex_count));}
    const char* history=std::getenv("AMR_LOD_HISTORY");
    if(history){std::ifstream f(history);int l;while(f>>l)selection.push_back(l);}
    vita::SceneLodOptions options;
    if(argc==15 && (!options.set("lod_merge",argv[12])||!options.set("lod_index16",argv[13])||!options.set("lod_merge_extent",argv[14])))return 2;
    vita::scene_lod_plan(lods,input.draws,camera,960,960.f/544,std::stof(argv[11]),&selection,&plan,&indices,&centers,&source_centers,true,&options);
    // Canonical selected geometry and render state, independent of draw grouping/rebasing.
    std::vector<std::array<uint32_t,7>> canonical;
    for(const auto& d:plan){
        const auto* mat=d.material_index<0?nullptr:&mapped.materials[size_t(d.material_index)];
        const int lm=d.lightmap_index<0?-1:mapped.lightmaps[size_t(d.lightmap_index)].texture_index;
        for(uint32_t j=0;j<d.index_count;j+=3)canonical.push_back({
            d.first_vertex+indices[d.first_index+j],d.first_vertex+indices[d.first_index+j+1],d.first_vertex+indices[d.first_index+j+2],
            uint32_t(mat?mat->texture_index:-1),mat?mat->flags:0,uint32_t(lm),uint32_t(d.binding_index)});
    }
    if(options.index16)for(auto i:indices)if(i>65535){std::fprintf(stderr,"U16 overflow\n");return 1;}
    std::sort(canonical.begin(),canonical.end());
    std::ofstream exact(out+"/geometry-state.bin",std::ios::binary);
    exact.write(reinterpret_cast<const char*>(canonical.data()),canonical.size()*sizeof(canonical[0]));exact.close();
    if(history){std::ofstream f(history);for(int l:selection)f<<l<<'\n';}
    uint64_t totals[2]{},drawcounts[2]{},hist[3]{};
    for(int s:selection)if(s>=0)++hist[s];
    for(bool enabled:{false,true}){
        const auto&data=enabled?mapped:baseline;Scene scene;scene.irradiance=true;
        auto base=[](std::string s){if(s.size()>5&&s.substr(s.size()-5)==".vtex")s.resize(s.size()-5);return s;};
        for(auto&n:data.textures)scene.textures.push_back(base(n));
        for(auto&m:data.materials){SceneMaterial a;a.name=m.name;if(m.texture_index>=0)a.texture=scene.textures[m.texture_index];a.two_sided=m.flags&vita::kMaterialTwoSided;a.masked=m.flags&vita::kMaterialMasked;a.translucent=m.flags&vita::kMaterialTranslucent;a.additive=m.flags&vita::kMaterialAdditive;a.modulate=m.flags&vita::kMaterialModulate;scene.materials.push_back(a);}
        for(auto&lm:data.lightmaps){SceneLightmap a;a.name=lm.name;if(lm.texture_index>=0)a.texture=scene.textures[lm.texture_index];scene.lightmaps.push_back(a);}
        auto vertex=[&](uint32_t vi){auto&v=data.vertices[vi];RenderVertex a;a.pos={v.x,v.y,v.z};a.u=half_to_float(v.u);a.v=half_to_float(v.v);vita::irradiance_vertex_uv(v,&a.u2,&a.v2);return a;};
        if(!enabled){scene.indices.assign(data.indices.begin(),data.indices.end());for(uint32_t vi=0;vi<data.vertices.size();++vi)scene.vertices.push_back(vertex(vi));
            for(auto&d:data.draws){if(!std::atoi(argv[10])&&!vita::scene_bounds_visible(vita::scene_draw_bounds(data,d),matrix))continue;
                SceneDraw a;a.first_index=d.first_index;a.index_count=d.index_count;a.first_vertex=d.first_vertex;a.vertex_count=d.vertex_count;a.material=d.material_index;a.lightmap=d.lightmap_index;scene.draws.push_back(a);totals[0]+=d.index_count/3;++drawcounts[0];}}
        else {for(auto&d:plan){++drawcounts[1];totals[1]+=d.index_count/3;std::map<uint32_t,uint16_t> remap;
                SceneDraw a;a.material=d.material_index;a.lightmap=d.lightmap_index;a.first_vertex=uint32_t(scene.vertices.size());a.first_index=uint32_t(scene.indices.size());
                auto flush=[&](){a.vertex_count=uint32_t(remap.size());a.index_count=uint32_t(scene.indices.size())-a.first_index;if(a.index_count)scene.draws.push_back(a);a.first_vertex=uint32_t(scene.vertices.size());a.first_index=uint32_t(scene.indices.size());remap.clear();};
                for(uint32_t j=0;j<d.index_count;j+=3){if(remap.size()+3>65535)flush();for(int k=0;k<3;++k){uint32_t vi=d.first_vertex+indices[d.first_index+j+k];auto f=remap.find(vi);uint16_t local;if(f==remap.end()){local=uint16_t(remap.size());remap[vi]=local;scene.vertices.push_back(vertex(vi));}else local=f->second;scene.indices.push_back(local);}}flush();}}
        std::vector<Image> images(scene.textures.size());for(size_t t=0;t<images.size();++t)if(!load_image(argv[2],scene.textures[t],&images[t]))return 1;
        Camera cam;cam.eye={camera.x,camera.y,camera.z};cam.fwd={std::cos(camera.yaw)*std::cos(camera.pitch),std::sin(camera.yaw)*std::cos(camera.pitch),std::sin(camera.pitch)};cam.right={-std::sin(camera.yaw),std::cos(camera.yaw),0};cam.up=cross(cam.fwd,cam.right);cam.width=960;cam.height=544;cam.focal=960.f*.5f/std::tan(std::stof(argv[9])*float(M_PI)/360);
        render_view(scene,images,cam,out+(enabled?"/on.png":"/off.png"),false,false,nullptr,false,false,
                    "post",2.2f,vita::post_volume_for_scene(argv[1]),true);
    }
    std::ofstream json(out+"/counts.json");json<<"{\"triangles\":["<<totals[0]<<','<<totals[1]<<"],\"batches\":["<<drawcounts[0]<<','<<drawcounts[1]<<"],\"lod_clusters\":["<<hist[0]<<','<<hist[1]<<','<<hist[2]<<"],\"vsc_bytes\":"<<input.file_bytes<<",\"sidecar_bytes\":"<<lods.file_bytes<<",\"gpu_geometry_bytes_off\":"<<input.vertices.size()*24+input.indices.size()*2<<",\"gpu_geometry_bytes_on\":"<<input.vertices.size()*24+input.indices.size()*(options.index16?2:4)<<"}\n";
    std::ofstream choices(out+"/choices.csv");choices<<"cluster,lod,error0,error1,error2\n";for(size_t i=0;i<selection.size();++i)choices<<i<<','<<selection[i]<<','<<lods.clusters[i].error[0]<<','<<lods.clusters[i].error[1]<<','<<lods.clusters[i].error[2]<<'\n';
}
