#include <cassert>
#include <cmath>
extern "C" void countercurrent_probe(float*, float, float);
int main() {
    float out[2]{};
    countercurrent_probe(out,0.f,0.f);
    assert(out[0]==0.f && out[1]==0.f);
    countercurrent_probe(out,1.f,0.f);
    assert(out[0]==1.f && out[1]==0.f);
    countercurrent_probe(out,0.5f,0.f); assert(out[1]>0.f);
    countercurrent_probe(out,2.f,0.f); assert(out[1]<0.f);
    for(int i=-64;i<=64;++i) for(int j=-64;j<=64;++j) {
        const float x=i/8.f,y=j/8.f;
        countercurrent_probe(out,x,y);
        const float radius2=x*x+y*y;
        assert(std::isfinite(out[0]) && std::isfinite(out[1]));
        assert(std::abs(out[0]*out[0]+out[1]*out[1]-radius2)<=4e-5f*(1.f+radius2));
        float opposite[2]; countercurrent_probe(opposite,-x,-y);
        assert(std::abs(out[0]+opposite[0])<1e-5f && std::abs(out[1]+opposite[1])<1e-5f);
    }
}
