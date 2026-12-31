#include "../OptiScaler/framegen/supermotion/PlayLog.h"
#include <string>
#include <cstdarg>
#include <fstream>
static void Trace(const char* format,...) {
    char msg[1024]{};
    va_list args;
    va_start(args,format);
    vsnprintf(msg,sizeof(msg),format,args);
    va_end(args);
    NodixPlay::line(msg,strlen(msg),false);
}
#include "../OptiScaler/framegen/supermotion/PlayStats.h"
int main() {
    const wchar_t* name=L"play-check.log";
    NodixPlay::start(_wfsopen(name,L"w",_SH_DENYWR),name);
    if (!NodixPlay::active.load()) return 1;
    NodixPlayStats stats;
    for(int i=0;i<=500;++i) {
        const double t=1.+i*.01;
        stats.present(t,i%2==1,t-.04,i/2+1);
    }
    Sleep(600);
    std::ifstream in("play-check.log");
    std::string line;
    std::getline(in,line);
    if (line.find("realFPS=50.00 outputFPS=100.00")==std::string::npos ||
        line.find("sourceToPresentMs=40.00")==std::string::npos) return 2;
    in.close();
    Trace("closing");
    NodixPlay::stop();
    std::ifstream end("play-check.log");
    std::getline(end,line);
    std::getline(end,line);
    return line.find("closing")==std::string::npos ? 3 : 0;
}
