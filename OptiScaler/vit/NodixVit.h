#pragma once
struct ID3D12GraphicsCommandList;
namespace NodixVit {
void* QueryOriginal(unsigned id);
unsigned Mode();
// Sample named launches actually submitted on this thread, after reuse filtering.
struct Evidence { unsigned vit=0, swin=0, decoder=0, other=0; };
void StartSample(ID3D12GraphicsCommandList*);
Evidence FinishSample();
void* Wrap(unsigned id, void* raw);
void Begin(ID3D12GraphicsCommandList*, const void* feature, unsigned frame, bool reset);
void End(bool success);
void Clear();
void Close();
void Report(char* buffer, unsigned capacity);
}
