#include "vita/pc_post_math.h"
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
    float a[21], linear[3], rgb[3];
    while (std::fread(a, sizeof(float), 21, stdin) == 21) {
        amr::MePostSettings p;
        for (int k=0;k<3;++k) {
            linear[k]=a[k]*a[3];
            p.highlights[k]=a[4+k];
            p.shadows[k]=a[7+k];
            p.midtones[k]=a[10+k];
            for(int j=0;j<=p.segments;++j){
                p.slope[j][k]=a[15+k];
                p.intercept[j][k]=a[18+k];
            }
        }
        p.desaturation=a[13];
        amr::vita::me_grade(p,linear,rgb,a[14]);
        if(std::fwrite(rgb,sizeof(float),3,stdout)!=3)return 1;
    }
    return std::ferror(stdin)||std::fflush(stdout);
}
