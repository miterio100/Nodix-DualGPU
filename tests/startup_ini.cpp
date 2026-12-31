#include "../OptiScaler/NodixStartup.h"
struct Profile {
    mutable char text[128]{};
    bool GetBoolValue(const char*,const char*,bool) const { return false; }
    const char* GetValue(const char* group,const char* field,const char*) const {
        GetPrivateProfileStringA(group,field,"missing",text,sizeof(text),".\\OptiScaler.ini");
        return strcmp(text,"missing") ? text : nullptr;
    }
};
int main(){
    SetEnvironmentVariableA("NODIX_ALLOCATOR_RING","6");
    auto result=NodixStartup::load(Profile{});
    if(result.rejected || result.applied<80 || result.detail) return 1;
    auto is=[](const char* k,const char* expected){
        char v[16]{};
        return GetEnvironmentVariableA(k,v,sizeof(v)) && !strcmp(v,expected);
    };
    if(!is("NODIX_ALLOCATOR_RING","6") || !is("NODIX_RECEIVER_COPY_QUEUE","1") ||
       !is("NODIX_TRIPLE_FG","1") || !is("NODIX_NR_MODEL","A") || !is("NODIX_NR_PASS2_Y","67") ||
       !is("NODIX_NR_PASS_TIMING","0")) return 2;
    const char* hdrKeys[] = { "NODIX_HDR_ASYNC", "NODIX_HDR_RING", "NODIX_HDR_DESCRIPTOR_RING", "NODIX_HDR_BATCH_FG", "NODIX_HDR_DIRECT_RESOLVE", "NODIX_NR_DIRECT_INPUT", "NODIX_NR_DIRECT_OUTPUT", "NODIX_HDR_FUSED_RESIDUAL", "NODIX_DEFER_COLOR_WAIT", "NODIX_EARLY_AUX_DMA" };
    for (auto key : hdrKeys) {
        const char* expected = !strcmp(key, "NODIX_HDR_ASYNC") ? "1" : "0";
        if (!is(key,expected) || !NodixStartup::valid(key,"1") || NodixStartup::valid(key,"2")) return 3;
    }
    return 0;
}
