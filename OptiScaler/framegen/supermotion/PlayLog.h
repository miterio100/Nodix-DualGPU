#pragma once
#include <windows.h>
#include <share.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

// Session log for the in-process receiver. No D3D calls, GPU waits or file
// operations in push(). One pending work item, two preallocated byte buffers.
namespace NodixPlay {
inline constexpr size_t Capacity=256*1024;
struct Batch { char data[Capacity]; size_t size; };
inline Batch batches[2]{};
inline unsigned current=0;
inline SRWLOCK gate=SRWLOCK_INIT;
inline std::mutex writer;
inline std::atomic<bool> active{false};
inline std::atomic<unsigned> dropped{0};
inline bool scheduled=false;
inline FILE* output=nullptr;
inline HANDLE wake=nullptr;
inline HMODULE owner=nullptr;
inline wchar_t path[MAX_PATH]{};
inline unsigned long long written=0;
inline unsigned ioErrors=0;

inline void drain(bool closing=false) {
    std::lock_guard<std::mutex> fileLock(writer);
    AcquireSRWLockExclusive(&gate);
    auto& b=batches[current];
    current^=1;
    if (!closing) scheduled=false;
    const unsigned lost=dropped.exchange(0);
    ReleaseSRWLockExclusive(&gate);
    if (output) {
        if (written >= 16ull*1024*1024 && path[0]) {
            wchar_t part[MAX_PATH+24]{};
            swprintf_s(part,L"%ls.previous",path);
            fclose(output);
            const bool moved=MoveFileExW(path,part,MOVEFILE_REPLACE_EXISTING)!=FALSE;
            output=_wfsopen(path,moved ? L"w" : L"a",_SH_DENYWR);
            written=0;
            if (!moved || !output) ++ioErrors;
        }
        if (output) {
            if (lost || ioErrors) fprintf(output,"[Play] droppedLines=%u writeErrors=%u\n",lost,ioErrors);
            if (b.size && fwrite(b.data,1,b.size,output)!=b.size) ++ioErrors;
            written+=b.size;
            if (fflush(output)!=0) ++ioErrors;
            if (closing) { fclose(output); output=nullptr; }
        }
    }
    b.size=0;
}
inline void CALLBACK pump(PTP_CALLBACK_INSTANCE,void*) {
    if (wake) WaitForSingleObject(wake,250);
    drain();
}
inline void start(FILE* file,const wchar_t* name) {
    std::lock_guard<std::mutex> fileLock(writer);
    output=file;
    written=0;
    ioErrors=0;
    if (!file) return;
    if (!wake) wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if (!owner) GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(&gate),&owner);
    wcsncpy_s(path,name,_TRUNCATE);
    active.store(true);
}
inline void stop() {
    if (!active.exchange(false)) return;
    if (wake) SetEvent(wake);
    drain(true);
}
inline void push(const char* text,size_t length,bool urgent=false) {
    if (!active.load()) return;
    if (!TryAcquireSRWLockExclusive(&gate)) { ++dropped; return; }
    if (!active.load()) { ReleaseSRWLockExclusive(&gate); return; }
    auto& b=batches[current];
    if (length<=Capacity-b.size) {
        memcpy(b.data+b.size,text,length);
        b.size+=length;
    } else ++dropped;
    const bool launch=!scheduled;
    scheduled=true;
    urgent=urgent || b.size>Capacity*3/4;
    ReleaseSRWLockExclusive(&gate);
    if (urgent && wake) SetEvent(wake);
    if (launch) {
        TP_CALLBACK_ENVIRON env;
        InitializeThreadpoolEnvironment(&env);
        if (owner) SetThreadpoolCallbackLibrary(&env,owner);
        if (!TrySubmitThreadpoolCallback(pump,nullptr,&env)) {
            AcquireSRWLockExclusive(&gate);
            scheduled=false;
            ReleaseSRWLockExclusive(&gate);
            ++dropped;
        }
        DestroyThreadpoolEnvironment(&env);
    }
}
inline void line(const char* text,size_t len,bool opti,bool urgent=false) {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    char msg[2192];
    const int n=_snprintf_s(msg,sizeof(msg),_TRUNCATE,"%02u:%02u:%02u.%03u  %s%.*s\n",
        time.wHour,time.wMinute,time.wSecond,time.wMilliseconds,opti ? "[Opti] " : "",
        int(len>2090 ? 2090 : len),text);
    if(n>0) push(msg,size_t(n),urgent);
}
}
