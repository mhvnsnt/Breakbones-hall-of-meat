#include "scene_lod_cook.h"
#include <fstream>
#include <sstream>
#include <cstdio>
using namespace amr;using namespace amr::vita;
int main(int argc,char**argv){
    if(argc!=4 && argc!=5){std::fprintf(stderr,"usage: amr_scene_lod_build source.vsc source-map.csv output.vsl [cell_size]\n");return 2;}
    const float cell_size=argc==5?std::stof(argv[4]):2048.f;
    if(!std::isfinite(cell_size)||cell_size<256||cell_size>16384)return 2;
    SceneData scene;SceneLods s;std::string error;
    if(!load_scene_file(argv[1],&scene,&error)||!(scene.flags&kSceneBakedIrradiance)){std::fprintf(stderr,"%s: baked VSC required\n",error.c_str());return 1;}
    std::vector<uint32_t> levels(scene.indices.size()/3,UINT32_MAX);std::map<std::string,uint32_t> ids;
    std::ifstream csv(argv[2]);std::string line;std::getline(csv,line);
    while(std::getline(csv,line)){std::istringstream row(line);std::string a,b,name;std::getline(row,a,',');std::getline(row,b,',');std::getline(row,name);
        uint64_t first=std::stoull(a),count=std::stoull(b);if(first%3||count%3||first+count>scene.indices.size()||name.empty())return 2;
        if(!ids.count(name)){ids[name]=uint32_t(s.levels.size());s.levels.push_back(name);}
        for(uint64_t j=first/3;j<(first+count)/3;++j){if(levels[j]!=UINT32_MAX)return 2;levels[j]=ids[name];}}
    if(std::find(levels.begin(),levels.end(),UINT32_MAX)!=levels.end())return 2;
    const auto stats = cook_scene_lods(scene, levels, cell_size, s);
    const auto& totals = stats.triangles;
    const auto& maxerror = stats.errors;
    if(!write_scene_lods(argv[3],argv[1],s,&error,&scene.draws)){std::fprintf(stderr,"%s\n",error.c_str());return 1;}
    SceneLods checked;if(!load_scene_lods(argv[3],argv[1],scene,&checked,&error)){std::fprintf(stderr,"self validation: %s\n",error.c_str());return 1;}
    if (s.indices != checked.indices) {
        std::fprintf(stderr,"sidecar changed LOD triangles\n");
        return 1;
    }
    std::printf("levels %zu clusters %zu far groups %zu sidecar %zu bytes\n",s.levels.size(),s.clusters.size(),s.groups.size(),checked.file_bytes);
    for(int l=0;l<3;++l)std::printf("LOD%d triangles %llu ratio %.5f max_error %.4f\n",l,(unsigned long long)totals[l],double(totals[l])/totals[0],maxerror[l]);
}
