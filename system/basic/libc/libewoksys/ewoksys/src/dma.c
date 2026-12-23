#include <ewoksys/dma.h>
#include <ewoksys/syscall.h>
#include <sysinfo.h>
#include <string.h>
#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Registry of the buffers this process got from dma_alloc*(): lets the read
 * path recognise a caller buffer the device can fill directly, without
 * trusting the blind linear offset of dma_phy_addr(). */
#define DMA_REG_MAX 128
static struct {
    ewokos_addr_t va;
    ewokos_addr_t phys;
    uint32_t size;
    int cached;
    int external;
} _dma_reg[DMA_REG_MAX];
static pthread_mutex_t _dma_reg_lock = PTHREAD_MUTEX_INITIALIZER;

static void dma_reg_add(ewokos_addr_t va, uint32_t size, int cached) {
    if(va == 0)
        return;
    pthread_mutex_lock(&_dma_reg_lock);
    for(int i = 0; i < DMA_REG_MAX; i++) {
        if(_dma_reg[i].va == 0) {
            _dma_reg[i].va = va;
            _dma_reg[i].phys = 0;
            _dma_reg[i].size = size;
            _dma_reg[i].cached = cached;
            _dma_reg[i].external = 0;
            break;
        }
    }
    pthread_mutex_unlock(&_dma_reg_lock);
}

int dma_register_external(ewokos_addr_t va, ewokos_addr_t phys, uint32_t size) {
    if(va == 0 || phys == 0 || size == 0)
        return -1;
    pthread_mutex_lock(&_dma_reg_lock);
    int free_i = -1;
    for(int i = 0; i < DMA_REG_MAX; i++) {
        if(_dma_reg[i].va == va) {
            _dma_reg[i].phys = phys;
            _dma_reg[i].size = size;
            _dma_reg[i].cached = 1;
            _dma_reg[i].external = 1;
            pthread_mutex_unlock(&_dma_reg_lock);
            return 0;
        }
        if(free_i < 0 && _dma_reg[i].va == 0)
            free_i = i;
    }
    if(free_i < 0) {
        pthread_mutex_unlock(&_dma_reg_lock);
        return -1;
    }
    _dma_reg[free_i].va = va;
    _dma_reg[free_i].phys = phys;
    _dma_reg[free_i].size = size;
    _dma_reg[free_i].cached = 1;
    _dma_reg[free_i].external = 1;
    pthread_mutex_unlock(&_dma_reg_lock);
    return 0;
}

void dma_unregister_external(ewokos_addr_t va) {
    if(va == 0)
        return;
    pthread_mutex_lock(&_dma_reg_lock);
    for(int i = 0; i < DMA_REG_MAX; i++) {
        if(_dma_reg[i].va == va && _dma_reg[i].external) {
            _dma_reg[i].va = 0;
            _dma_reg[i].phys = 0;
            _dma_reg[i].size = 0;
            _dma_reg[i].cached = 0;
            _dma_reg[i].external = 0;
            break;
        }
    }
    pthread_mutex_unlock(&_dma_reg_lock);
}

int dma_range_cached(ewokos_addr_t va, uint32_t size, ewokos_addr_t* phys) {
    int found = 0;
    pthread_mutex_lock(&_dma_reg_lock);
    for(int i = 0; i < DMA_REG_MAX; i++) {
        if(_dma_reg[i].va != 0 && _dma_reg[i].cached &&
                va >= _dma_reg[i].va &&
                size <= _dma_reg[i].size &&
                va - _dma_reg[i].va <= _dma_reg[i].size - size) {
            *phys = _dma_reg[i].external ?
                _dma_reg[i].phys + (va - _dma_reg[i].va) :
                dma_phy_addr(va);
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&_dma_reg_lock);
    return found;
}

ewokos_addr_t dma_alloc(uint32_t size) {
    ewokos_addr_t va = syscall1(SYS_DMA_ALLOC, size);
    dma_reg_add(va, size, 0);
    return va;
}

ewokos_addr_t dma_alloc_cached(uint32_t size) {
    ewokos_addr_t va = syscall1(SYS_DMA_ALLOC_CACHED, size);
    dma_reg_add(va, size, 1);
    return va;
}

void dma_free(ewokos_addr_t vaddr) {
    pthread_mutex_lock(&_dma_reg_lock);
    for(int i = 0; i < DMA_REG_MAX; i++)
        if(_dma_reg[i].va == vaddr)
            _dma_reg[i].va = 0;
    pthread_mutex_unlock(&_dma_reg_lock);
    syscall1(SYS_DMA_FREE, vaddr);
}

ewokos_addr_t dma_phy_addr(ewokos_addr_t vaddr) {
    return syscall1(SYS_DMA_PHY_ADDR, vaddr);
}

#ifdef __cplusplus
}
#endif
