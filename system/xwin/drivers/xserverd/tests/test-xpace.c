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
    for(unsigned i=0;i<3;i++)
        assert(xpace_next(&p,start+i*1100,start+i*1100+100,period,true)==1000);
    assert(xpace_next(&p,start+3300,start+3400,period,true)==period-3400);
    start=p.target;
    assert(xpace_next(&p,start,start+45500,period,false)==0);
    assert(p.target==start+2*period);
    assert(xpace_next(&p,start+45500,start+46500,period,false)==3*period-46500);
    assert(xpace_next(&p,start+50001,start+51001,8000,false)==7000);
    assert(xpace_next(&p,start+58001,start+66500,8000,true)==0);
    puts("XPACE_OK");
}
