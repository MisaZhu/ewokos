"""Property checks against the production Widget++ dirty-region implementation."""
from pathlib import Path
import subprocess
import tempfile

header = Path(__file__).resolve().parents[3]/"libs/widget++/include/Widget/NativeSurface.h"
host = f"""
#include <cassert>
#include <random>
#include "{header}"
struct grect_t {{int x,y,w,h;}};
using Region = Ewok::NativeSurface::Region<grect_t>;
"""
check = """
int main() {
    std::mt19937 gen(731);
    for(int test=0;test<100;test++) {
        Region dirty={{0,0,96,64},{}};
        bool covered[64][96]={};
        for(int i=0;i<80;i++) {
            grect_t r={int(gen()%108)-6,int(gen()%76)-6,int(gen()%10),int(gen()%10)};
            dirty.add(r);
            assert(dirty.count<=16);
            for(int y=0;y<64;y++)for(int x=0;x<96;x++){
                covered[y][x]|=x>=r.x && x<r.x+r.w && y>=r.y && y<r.y+r.h;
                int hits=0;
                for(int j=0;j<dirty.count;j++){
                    grect_t d=dirty.rects[j];
                    assert(d.x>=0 && d.y>=0 && d.x+d.w<=96 && d.y+d.h<=64);
                    hits+=x>=d.x && x<d.x+d.w && y>=d.y && y<d.y+d.h;
                }
                assert(hits<=1 && (!covered[y][x] || hits));
            }
        }
    }
}
"""
with tempfile.TemporaryDirectory() as work:
    binary=Path(work)/"damage"
    subprocess.run(["c++","-x","c++","-std=c++17","-O2","-","-o",binary],
                   input=host+check, text=True, check=True)
    subprocess.run([binary], check=True)
print("Damage regions preserve coverage without double blending")
