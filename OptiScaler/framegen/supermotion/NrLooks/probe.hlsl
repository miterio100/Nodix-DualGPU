// Compare each evaluation with its own input at matching dimensions.
Texture2D<float4> srcPic : register(t0);
Texture2D<float4> dstPic : register(t1);
RWTexture2D<float4> values : register(u0);
cbuffer SampleArgs : register(b0) { uint w,h,passIndex,phase; };
groupshared float2 partials[256];
[numthreads(16,16,1)]
void main(uint3 t:SV_GroupThreadID,uint idx:SV_GroupIndex) {
    float2 acc=0;
    for(uint i=0;i<16;i++) {
        uint2 cell=t.xy+16*uint2(i%4,i/4);
        float2 uv=(float2(cell)+float2(.125+.25*(phase%4),.125+.25*((phase/4)%4)))/64;
        uint2 p=min(uint2(uv*float2(w,h)),uint2(w-1,h-1));
        float3 delta=abs(srcPic[p].rgb-dstPic[p].rgb);
        acc.x+=(delta.x+delta.y+delta.z)/3.0;
        acc.y=max(acc.y,max(delta.x,max(delta.y,delta.z)));
    }
    partials[idx]=acc;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for(uint stride=128;stride>0;stride>>=1) {
        if(idx<stride) {
            partials[idx].x+=partials[idx+stride].x;
            partials[idx].y=max(partials[idx].y,partials[idx+stride].y);
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if(idx==0) values[uint2(passIndex,0)]=float4(partials[0].x/4096.0,partials[0].y,0,0);
}
