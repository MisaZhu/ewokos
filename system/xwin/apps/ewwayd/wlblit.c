/* Deliberately separate from the compositor. g2d_shm_alloc shares its
 * pixels with the system. Never use client pixels or scanout addresses. */
#include <ewoksys/kernel_tic.h>
#include <g2dclient/g2dclient.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/proto.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { W=1024, H=512, PIXELS=W*H, BYTES=PIXELS*4, RUNS=32 };

static uint64_t now(void) {
    uint64_t ns;
    return kernel_tic_nsec(&ns)==0 ? ns:0;
}

/* g2d_blit uses proto_read_int, which treats an empty reply as zero.
 * Require a complete positive acknowledgement before touching either SHM. */
static int checked_blit(int pid,const g2d_blit_req_t *req) {
    proto_t in,out;
    PF->init(&in)->add(&in,req,sizeof(*req));
    PF->init(&out);
    int rc=dev_cntl_by_pid(pid,G2D_DEV_CNTL_BLIT,&in,&out);
    if(rc==0) {
        int32_t bytes=0;
        void *reply=proto_read(&out,&bytes);
        if(reply && bytes==sizeof(int32_t)) memcpy(&rc,reply,sizeof(int32_t));
        else rc=G2D_ERR_FAILED;
    }
    PF->clear(&out);
    PF->clear(&in);
    return rc;
}

int main(int argc,char **argv) {
    uint32_t ver=0,hz=0,*src=NULL,*dst=NULL;
    int sid,did,status=1;
    int g2d=argc==2 && !strcmp(argv[1],"g2d");
    if(!g2d && (argc!=2 || strcmp(argv[1],"cpu"))) {
        puts("usage: wlblit cpu|g2d");
        return 1;
    }
    int pid=g2d ? dev_get_pid("/dev/g2d"):-1;
    if(g2d && (pid<=0 || g2d_get_version(&ver)!=G2D_OK || ver!=690)) {
        printf("WL_BLIT unavailable version=%u hz=%u fallback=cpu\n",ver,hz);
        return 2;
    }
    /* QCOM8GEN3 has a compiler target even when clock data is absent. */
    if(g2d && g2d_get_clock(&hz)!=G2D_OK) hz=0;
    if(g2d_shm_alloc(BYTES,&sid,&src)!=G2D_OK) return 1;
    if(g2d_shm_alloc(BYTES,&did,&dst)!=G2D_OK) goto done;
    g2d_blit_req_t req;
    g2d_rect_t rect=g2d_rect(0,0,W,H);
    g2d_blit_req_init(&req,g2d_canvas(did,BYTES,W,H),g2d_canvas(sid,BYTES,W,H),rect,rect,255);
    for(unsigned i=0;i<PIXELS;i++) src[i]=0xff000000u|((i*2654435761u)>>8);
    for(int i=0;i<RUNS;i++) {
        memset(dst,0,BYTES);
        src[i]^=0xffffffu;
        uint64_t begin=now();
        int rc=0;
        if(g2d) rc=checked_blit(pid,&req);
        else memcpy(dst,src,BYTES);
        uint64_t end=now();
        if(rc!=G2D_OK) {
            printf("WL_BLIT error=%d fallback=cpu\n",rc);
            /* IPC failure and handler errors overlap. Any unconfirmed
             * completion retains both mappings until hardware reset. */
            puts("WL_BLIT quarantined until hardware reset");
            for(;;) usleep(1000000);
        }
        if(memcmp(dst,src,BYTES)!=0) {
            puts("WL_BLIT mismatch fallback=cpu");
            goto done;
        }
        if(!begin || end<begin || end-begin>0xffffffffu) goto done;
        printf("WL_BLIT mode=%s version=%u hz=%u sample=%d ns=%u fine=%d scratch=%u power_mw=NA equal=1\n",
               argv[1],ver,hz,i,(unsigned)(end-begin),kernel_tic_fine_available(),2u*BYTES);
    }
    status=0;
done:
    if(dst) g2d_shm_free(dst);
    g2d_shm_free(src);
    return status;
}
