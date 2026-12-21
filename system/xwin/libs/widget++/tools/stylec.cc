// Host-only compiler. Build via make ARCH=aarch64 stylec, then run
// aarch64/stylec SaveButton 'bg-accent hover:bg-blue-600 p-2' >SaveButton.h
// Include the generated header and call Style::resolve(SaveButton, state, width).
#include <Widget/Style.h>
#include <stdio.h>
#include <string.h>

namespace Ewok { bool compileStyle(const char*,void (*)(StyleOp)); }

static bool identifier(const char* name) {
    // Emit global declarations only with unreserved C++ identifiers.
    if(!*name || *name=='_' || strstr(name,"__")) return false;
    static const char* const reserved[]={
        "alignas","alignof","and","and_eq","asm","auto","bitand","bitor","bool","break",
        "case","catch","char","char8_t","char16_t","char32_t","class","compl","concept","const",
        "consteval","constexpr","constinit","const_cast","continue","co_await","co_return","co_yield",
        "decltype","default","delete","do","double","dynamic_cast","else","enum","explicit","export",
        "extern","false","float","for","friend","goto","if","inline","int","long","mutable","namespace",
        "new","noexcept","not","not_eq","nullptr","operator","or","or_eq","private","protected",
        "public","register","reinterpret_cast","requires","return","short","signed","sizeof","static",
        "static_assert","static_cast","struct","switch","template","this","thread_local","throw","true",
        "try","typedef","typeid","typename","union","unsigned","using","virtual","void","volatile",
        "wchar_t","while","xor","xor_eq","main","Ewok"
    };
    for(auto word:reserved) if(strcmp(name,word)==0) return false;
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
