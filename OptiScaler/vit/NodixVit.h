#pragma once
struct ID3D12GraphicsCommandList;
namespace NodixVit {
void* QueryOriginal(unsigned id);
unsigned Mode();
void* Wrap(unsigned id, void* raw);
void Begin(ID3D12GraphicsCommandList*, const void* feature, unsigned frame, bool reset);
void End(bool success);
void Clear();
void Close();
void Report(char* buffer, unsigned capacity);
}
