#pragma once
#include <atomic>
#include <mutex>
#include <sstream>
#include <string>
#include <chrono>
#include <algorithm>
#include <cstdint>
#include <initializer_list>

// Publish all six sizes, count and look in one operation. The UI never
// manipulates live handles. Present consumes an edit at a frame boundary.
namespace LiveNr {
using Word = std::uint64_t;
// Independent receiver look, shared by the menu, slots and the render snapshot.
// Integer percentages keep the saved representation locale independent.
struct PassLook {
    int follow=0,style=0,intensity=100,structure=100,tone=100,mask=1,skin=100,matchSkin=0;
};
struct ReceiverLook {
    int enabled=0,ui=1,shape=0,radius=2,keep=1,lighting=100;
    PassLook pass[6]{};
    int amount=100,colour=100,tone=100,detail=100,halo=45,brighten=100,darken=100,
        hue=100,chroma=100,low=100,mid=100,high=100,up=0,down=0,limit=0,highlights=75,shadows=50;
    template<class F> void fields(F visit) {
        visit(enabled,1); visit(ui,1); visit(shape,1); visit(radius,8); visit(keep,1); visit(lighting,100);
        for(auto& p:pass) {
            visit(p.follow,1); visit(p.style,2); visit(p.intensity,100); visit(p.structure,100);
            visit(p.tone,100); visit(p.mask,1); visit(p.skin,100); visit(p.matchSkin,1);
        }
        visit(amount,300); visit(colour,100); visit(tone,200); visit(detail,200); visit(halo,100);
        for(int* x:{&brighten,&darken,&hue,&chroma,&low,&mid,&high}) visit(*x,200);
        visit(up,400); visit(down,400); visit(limit,100); visit(highlights,100); visit(shadows,100);
    }
    std::string encode() const {
        std::ostringstream out;
        auto copy=*this;
        out<<1;
        copy.fields([&](int x,int){out<<' '<<x;});
        return out.str();
    }
    bool read(std::istream& in) {
        ReceiverLook value;
        int v=0;
        bool ok=bool(in>>v) && v==1;
        value.fields([&](int& x,int hi){ok=ok && bool(in>>x) && x>=0 && x<=hi;});
        if(!ok || value.radius<1 || value.pass[0].follow) return false;
        *this=value;
        return true;
    }
    static ReceiverLook decode(const std::string& text) {
        ReceiverLook r;
        if(!text.empty() && text!="auto"){std::istringstream in(text); r.read(in);}
        return r;
    }
};
struct PhotoSettings {
    bool enabled;
    int compare;
    float intensity[6];
    float skin,contrast,roll,bloom,vignette,grain;
    ReceiverLook look{};
    bool builtin=false;
};
inline std::mutex photoLock;
inline PhotoSettings photoState{};
inline std::atomic<int> model{-1};
inline std::atomic<unsigned> fp8Evidence[6]{};
inline std::atomic<int> effectiveTone{-1}, effectiveLaterTone{-1}, effectiveGain{100};
inline std::atomic<bool> photoActive{false};
inline PhotoSettings photoSnapshot() {
    std::lock_guard<std::mutex> lock(photoLock);
    return photoState;
}
template<class C> inline void publishPhoto(C* cfg,int compare=0,bool builtin=false) {
    auto pct=[](int v){ return std::clamp(v,0,100)*.01f; };
    auto next=PhotoSettings{cfg->GitcPhotorealistic.value_or_default(),compare,
            {pct(cfg->PhotoIntensity1.value_or_default()),
             pct(cfg->PhotoIntensity2.value_or_default()),
             pct(cfg->PhotoIntensity3.value_or_default()),
             pct(cfg->PhotoIntensity4.value_or_default()),
             pct(cfg->PhotoIntensity5.value_or_default()),
             pct(cfg->PhotoIntensity6.value_or_default())},
            pct(cfg->PhotoFaceProtection.value_or_default()),
            pct(cfg->PhotoLocalContrast.value_or_default()),
            pct(cfg->PhotoHighlightRollOff.value_or_default()),
            pct(cfg->PhotoBloom.value_or_default()),
            pct(cfg->PhotoVignette.value_or_default()),
            pct(cfg->PhotoGrain.value_or_default())};

    next.look=ReceiverLook::decode(cfg->ReceiverLookData.value_or_default());
    next.builtin=builtin;
    std::lock_guard<std::mutex> lock(photoLock);
    photoState=next;
}
inline std::atomic<Word> pending{0}, applied{0}, input{0};
// Independent of NR history. Slider edits must not flush the relay.
inline std::atomic<int> postSharpness{0}, effectiveSharpness{-1};
inline std::atomic<unsigned> activeCurve{0}, rejectedCurve{0};
inline std::atomic<Word> quietUntil{0};
inline Word nowMs() {
    return Word(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline void request(Word next,bool dragging=false) {
    // Only coalesce continuous edits. A release or a combo selection is immediate.
    quietUntil.store(dragging ? nowMs()+150 : 0);
    pending.store(next);
}
inline Word consume() {
    if (!pending.load()) return 0;
    const auto due=quietUntil.load();
    if (due && nowMs()<due) return 0;
    return pending.exchange(0);
}
inline std::atomic<unsigned> outputSize{0}, requested{0};
inline std::atomic<unsigned> effective[6]{}, accepted{0}, activeLook{0}, activeLocal{0};
inline std::atomic<int> strength{100}, colour{100}, detail{100}, tone{100}, split{0}, exposure{0};
inline std::atomic<bool> meter{false}, measure{false}, hdrActive{false};
inline std::atomic<int> halo{45}, brighten{100}, darken{100}, hue{100}, saturation{100};
inline std::atomic<int> lowBand{100}, midBand{100}, highBand{100}, maxUp{0}, maxDown{0}, maxChroma{0};
inline std::atomic<int> highlights{75}, shadows{50}, preview{0}, divider{50};
inline std::atomic<int> sentSkin[6]{}, sentMask[6]{}, sentUi{1};
inline std::atomic<unsigned> appliedStyle[6]{},appliedIntensity[6]{},appliedTone[6]{},appliedStructure[6]{};
inline std::atomic<unsigned> previewActive{0}, samplesReady{0};
inline std::atomic<float> meanDelta[6]{}, peakDelta[6]{};
inline unsigned pack(unsigned w,unsigned h) { return (h<<16)|w; }
inline void observe(unsigned w,unsigned h,unsigned ow,unsigned oh) {
    input.store(w>=64 && h>=64 && w<=ow && h<=oh && ow<=65535 && oh<=65535
        ? Word(pack(w,h)) | (Word(pack(ow,oh))<<32) : 0);
}
struct Settings {
    Word bits;
    bool menu() const { return (bits & 8)!=0; }
    unsigned localSr() const { return menu() ? unsigned((bits>>50)&3) : 0; }
    unsigned curve() const { return menu() ? unsigned((bits>>52)&7) : 0; }
    unsigned count() const { return unsigned(bits & 7); }
    unsigned look() const { return unsigned((bits>>4)&3); }
    unsigned resolution() const { return unsigned((bits>>6)&3); }
    unsigned pct(unsigned i) const { return unsigned((bits>>(8+i*7))&127); }
};
inline Settings current() { return {applied.load()}; }
template<class C> inline Word snapshot(C* c) {
    Word b=std::clamp(c->DualPasses.value_or_default(),1,6);
    if(c->DualUseMenu.value_or_default()) b|=8;
    b|=Word(std::clamp(c->DualLook.value_or_default(),0,2))<<4;
    b|=Word(std::clamp(c->DualResolution.value_or_default(),0,2))<<6;
    b|=Word(std::clamp(c->DualLocalSr.value_or_default(),0,3))<<50;
    if (c->DualFp16.value_or_default()) b|=Word(std::clamp(c->DualCurve.value_or_default(),1,7))<<52;
    unsigned i=0;
    for(auto* v:{&c->DualPass1,&c->DualPass2,&c->DualPass3,&c->DualPass4,&c->DualPass5,&c->DualPass6}) {
        b|=Word(std::clamp(v->value_or_default(),25,100))<<(8+7*i);
        ++i;
    }
    return b;
}
inline void resetStatus() {
    model=-1; photoActive=false;
    effectiveTone=-1; effectiveLaterTone=-1; effectiveGain=100;
    for(auto& flags:fp8Evidence) flags=0;
    activeCurve=0;
    samplesReady=0;
    previewActive=0;
    hdrActive=false;
    accepted=0;
    requested=0;
    outputSize=0;
    activeLook=0;
    activeLocal=0;
    for(auto& size:effective) size=0;
}
}
