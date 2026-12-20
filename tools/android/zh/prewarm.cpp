// ReXGlue Android 0.43: open persisted Vulkan caches for blocking startup replay.
#include <android/log.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string_view>
#include "seed.h"
namespace rex::filesystem {
FILE* OpenFile(const std::filesystem::path&,std::string_view);
static bool prepare(FILE* file,const unsigned char* initial,size_t length,const char* kind){
    // The storage worker can wait for another request before flushing its last
    // record. Keep this pair unbuffered so a process exit cannot lose it.
    if (setvbuf(file,nullptr,_IONBF,0) || fseeko(file,0,SEEK_END)) return false;
    const auto existing=ftello(file);
    if (existing<0) return false;
    // Bionic opens append streams at EOF. Seed only empty files, never replace a user's cache.
    if (existing==0 && length && (fwrite(initial,1,length,file)!=length || fflush(file))) return false;
    if (fseeko(file,0,SEEK_SET)) return false;
    __android_log_print(ANDROID_LOG_INFO,"HarmonyWarmup","%s: existing=%lld seeded=%zu offset=%lld",kind,
        (long long)existing,existing==0?length:0,(long long)ftello(file));
    return true;
}
__attribute__((visibility("default")))
FILE* OpenWarm(const std::filesystem::path& path,std::string_view mode){
    auto file=OpenFile(path,mode);
    if(!file || mode!="a+b")return file;
    const auto name=path.filename();
    bool ok=true;
    if(name=="58410A7A.fbo.vk.xpso")
        ok=prepare(file,xpso,sizeof xpso,"pipelines");
    else if(name=="58410A7A.xsh")
        ok=prepare(file,xsh,sizeof xsh,"shaders");
    if (!ok) {fclose(file); return nullptr;}
    return file;
}
}
