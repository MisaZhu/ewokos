#pragma once
#include "../ewwayd/dpi.h"
#ifdef EW_DPI_IMPL
#include "p11.h"
#include "../ewwayd/dpi-prefs.h"
#include "../ewwayd/session-query.h"
/* Query the running compositor, never the pending user preference.
 * Existing windows and newly launched processes share one snapshot. */
static inline int dpi_init(const char *argv0) {
    int staged=argv0 && (!strncmp(argv0,P13_STAGE,sizeof(P13_STAGE)-1) ||
                         !strncmp(argv0,P12_STAGE,sizeof(P12_STAGE)-1));
    if(!staged && !dpi_selector()) return 0;
    int code=0;
    unsigned action=0;
    for(int i=0;i<3;i++) {
        if(!session_query(DPI_QUERY,&code,&action) && action==DPI_QUERY && dpi_valid(code)) {
            ew_dpi_profile=code;
            klog("NSH_DPI scale=%d font=%d touch=%d large=%d\n",dpi_scale(),dpi_font(),dpi_touch(),dpi_large());
            return 1;
        }
        usleep(50000);
    }
    return -1;
}
#endif
