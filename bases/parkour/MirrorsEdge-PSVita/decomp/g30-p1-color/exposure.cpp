#include "core/me_exposure.h"
#include <cstdio>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

int main() {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    float a[10];
    while (std::fread(a, sizeof(float), 10, stdin) == 10) {
        amr::MePostSettings s;
        s.manual=a[0]; s.speed_up=a[1]; s.speed_down=a[2]; s.high=a[3]; s.low=a[4];
        float v=amr::me_exposure_texel(s,{a[5],a[6],a[7]},a[8],a[9]);
        if(std::fwrite(&v,sizeof v,1,stdout)!=1)return 1;
    }
    return std::ferror(stdin)||std::fflush(stdout);
}
