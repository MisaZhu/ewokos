#include "../xpace.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    xpace_t p={0};
    uint64_t start=100000;
    const unsigned period=16667;
    assert(xpace_next(&p,start,start+4000,period,false)==12667);
    for(unsigned i=1;i<=600;i++) {
        uint64_t slot=100000+i*period;
        uint64_t t=slot+i%1000;
        assert(xpace_next(&p,t,t+50,period,true)==1000);
        assert(p.target==slot);
        assert(xpace_next(&p,t+1050,t+4050,period,false)==period-i%1000-4050);
        assert(p.target==slot+period);
    }
    start=p.target;
    for(unsigned i=0;i<2;i++)
        assert(xpace_next(&p,start+i*1100,start+i*1100+100,period,true)==1000);
    assert(xpace_next(&p,start+2200,start+2300,period,true)==2000);
    assert(xpace_next(&p,start+4300,start+4400,period,true)==2000);
    assert(xpace_next(&p,start+6400,start+6500,period,true)==period-6500);
    xpace_t bounded={0};
    assert(xpace_next(&bounded,start,start+7400,period,true)==period-7400);
    assert(!bounded.retries);
    xpace_t fast={0};
    assert(xpace_next(&fast,start,start+100,8000,true)==1000);
    assert(xpace_next(&fast,start+1100,start+1200,8000,true)==1000);
    assert(xpace_next(&fast,start+2200,start+2300,8000,true)==5700);
    assert(!fast.retries);
    start=p.target;
    assert(xpace_next(&p,start,start+45500,period,false)==0);
    assert(p.target==start+2*period);
    assert(xpace_next(&p,start+45500,start+46500,period,false)==3*period-46500);
    assert(xpace_next(&p,start+50001,start+51001,8000,false)==7000);
    assert(xpace_next(&p,start+58001,start+66500,8000,true)==0);
    assert(xpace_wait(period,false)==period);
    assert(xpace_wait(period,true)==1000);
    assert(xpace_wait(300,true)==300);
    puts("XPACE_OK");
}
