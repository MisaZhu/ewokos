// Host-only compiler. Build via make ARCH=aarch64 stylec, then run
// aarch64/stylec SaveButton 'bg-accent hover:bg-blue-600 p-2' >SaveButton.h
// Include the generated header and call Style::resolve(SaveButton, state, width).
#include <Widget/Style.h>
#include <stdio.h>
#include <string.h>

namespace Ewok { bool compileStyle(const char*,void (*)(StyleOp)); }

static bool identifier(const char* name) {
    if(!*name) return false;
    for(const char* p=name;*p;p++) {
        if((*p>='A'&&*p<='Z')||(*p>='a'&&*p<='z')||*p=='_') continue;
        if(p!=name && *p>='0' && *p<='9') continue;
        return false;
    }
    return true;
}

static unsigned count;
static void writeOp(Ewok::StyleOp op) {
    printf("    {0x%08xu,%u,%u,%u,%u},\n", (unsigned)op.value,
           (unsigned)op.field,(unsigned)op.states,(unsigned)op.breakpoint,(unsigned)op.semantic);
}

int main(int argc,char** argv) {
    if(argc!=3 || !identifier(argv[1])) {
        fprintf(stderr,"usage: stylec Identifier 'classes'\n");
        return 1;
    }
    if(!Ewok::compileStyle(argv[2],[](Ewok::StyleOp){count++;}) || !count) {
        fprintf(stderr,"empty or unsupported class list: %s\n",argv[2]);
        return 2;
    }
    printf("#pragma once\n#include <Widget/Style.h>\n"
           "static constexpr Ewok::StyleOp %s_ops[] = {\n",argv[1]);
    Ewok::compileStyle(argv[2],writeOp);
    printf("};\nstatic constexpr Ewok::StyleProgram %s = {%s_ops,%u};\n",argv[1],argv[1],count);
    return fflush(stdout) || ferror(stdout);
}
