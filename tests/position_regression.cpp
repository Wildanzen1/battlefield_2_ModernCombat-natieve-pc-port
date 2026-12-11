// Game-free regression: equivalent position exports must survive paired swizzles.
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include "../project/src/native_gpu/xenos_hlsl.h"
#include "../project/src/native_gpu/shader_compile.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
using Microsoft::WRL::ComPtr;
static void Check(HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("D3D failure"); }
static std::string Translate(const std::array<unsigned,4>& p, bool constant_first) {
  unsigned sw=0;
  for(unsigned i=0;i<4;++i) sw|=((p[i]-i)&3)<<(i*2);
  // EXEC_END with one position DP4, scalar retain_prev, no game microcode.
  const uint32_t ucode[]={0x1001,0x2000,0,
    62u|(1u<<15)|(1u<<16)|(50u<<26), (sw<<16)|(sw<<8),
    (15u<<24)|(constant_first?(1u<<30):(1u<<31))};
  bf2n::ShaderInfo info;
  auto source=bf2n::TranslateXenosShader(ucode,6,false,{},info);
  if(!info.ok) throw std::runtime_error(info.error);
  // Supply synthetic vertex input through constants, retaining the emitted ALU.
  const std::string original="r[0].x = float(vid);";
  auto at=source.find(original);
  if(at==std::string::npos) throw std::runtime_error("missing input initialization");
  source.replace(at,original.size(),"r[0] = c[1];");
  source+="\nRWStructuredBuffer<float4> result:register(u0);\n"
    "[numthreads(1,1,1)] void regressionMain(uint3 id:SV_DispatchThreadID) {result[0]=main(0).pos;}\n";
  return source;
}
int main() {
 try {
  ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx;
  Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
    D3D11_SDK_VERSION,&dev,nullptr,&ctx));
  std::array<float,1024> constants{};
  constants[0]=constants[1]=constants[2]=constants[3]=1;
  constants[4]=16777216; constants[5]=1; constants[6]=-16777216; constants[7]=1;
  std::array<uint32_t,264> state{};
  auto sf=[&](unsigned i,float f){state[232+i]=std::bit_cast<uint32_t>(f);};
  sf(0,1); sf(2,1); sf(4,1); sf(6,2); sf(7,2); state[240]=4;
  auto cb=[&](const void* bytes,UINT size) {
    D3D11_BUFFER_DESC d{}; d.ByteWidth=size; d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{bytes,0,0}; ComPtr<ID3D11Buffer> b;
    Check(dev->CreateBuffer(&d,&initial,&b)); return b;
  };
  auto cb0=cb(constants.data(),sizeof(constants)),cb1=cb(state.data(),sizeof(state));
  ctx->CSSetConstantBuffers(0,1,cb0.GetAddressOf()); ctx->CSSetConstantBuffers(1,1,cb1.GetAddressOf());
  D3D11_BUFFER_DESC d{}; d.ByteWidth=16; d.StructureByteStride=16;
  d.BindFlags=D3D11_BIND_UNORDERED_ACCESS; d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
  ComPtr<ID3D11Buffer> output,readback; Check(dev->CreateBuffer(&d,nullptr,&output));
  d.BindFlags=d.MiscFlags=d.StructureByteStride=0; d.Usage=D3D11_USAGE_STAGING;
  d.CPUAccessFlags=D3D11_CPU_ACCESS_READ; Check(dev->CreateBuffer(&d,nullptr,&readback));
  ComPtr<ID3D11UnorderedAccessView> uav;
  Check(dev->CreateUnorderedAccessView(output.Get(),nullptr,&uav));
  ctx->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);
  auto execute=[&](const std::string& source) {
    ComPtr<ID3DBlob> code,errors;
    auto hr=D3DCompile(source.data(),source.size(),nullptr,nullptr,nullptr,
      "regressionMain","cs_5_0",bf2n::kShaderCompileFlags,0,&code,&errors);
    if(FAILED(hr)&&errors) std::fputs(static_cast<const char*>(errors->GetBufferPointer()),stderr);
    Check(hr); ComPtr<ID3D11ComputeShader> shader;
    Check(dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
    ctx->CSSetShader(shader.Get(),nullptr,0); ctx->Dispatch(1,1,1);
    ctx->CopyResource(readback.Get(),output.Get()); D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(ctx->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped));
    std::array<uint32_t,4> result{}; std::memcpy(result.data(),mapped.pData,16);
    ctx->Unmap(readback.Get(),0); return result;
  };
  std::array<unsigned,4> p{0,1,2,3};
  auto expected=execute(Translate(p,true));
  if(expected[0]!=std::bit_cast<uint32_t>(1.0f)) throw std::runtime_error("incorrect canonical sum");
  unsigned cases=0;
  do {
    for(bool first:{false,true}) {
      auto source=Translate(p,first);
      if(execute(source)!=expected) throw std::runtime_error("non-invariant position export");
      ++cases;
    }
  } while(std::next_permutation(p.begin(),p.end()));
  // Confirm the cancellation input distinguishes the former accumulation order.
  auto legacy=Translate({0,1,3,2},true);
  auto at=legacy.find("xdot4(v0.xywz, v1.xywz)");
  if(at==std::string::npos) throw std::runtime_error("missing canonical export");
  legacy.replace(at,std::strlen("xdot4(v0.xywz, v1.xywz)"),"xdot4(v0, v1)");
  if(execute(legacy)==expected) throw std::runtime_error("regression input is not discriminating");

  // Homogeneous camera-plane (w == 0) and extreme tiny-w (1e-37, where x/w overflows FLT_MAX)
  // regression: translated VS must keep SV_Position finite without (x / w) * w -> NaN culling.
  {
    const uint32_t vs_direct[]={0x1001,0x2000,0,
      62u|(1u<<15)|(15u<<16)|(50u<<26), 0,
      (0u<<24)|(1u<<30)|(2u<<16)};  // ADDv oPos, c[2], r[0] (vid == 0 => r[0] == 0)
    bf2n::ShaderInfo info;
    auto vs_src=bf2n::TranslateXenosShader(vs_direct,6,false,{},info);
    if(!info.ok) throw std::runtime_error(info.error);
    vs_src+="\nRWStructuredBuffer<float4> result:register(u0);\n"
      "[numthreads(1,1,1)] void regressionMain(uint3 id:SV_DispatchThreadID) {result[0]=main(0).pos;}\n";

    // Case 1: w == 0.0f on camera plane -> finite homogeneous clip coords (10, 6, 0.25, 0).
    constants[8]=5.0f; constants[9]=-3.0f; constants[10]=0.25f; constants[11]=0.0f;
    ctx->UpdateSubresource(cb0.Get(),0,nullptr,constants.data(),0,0);
    auto w0_out=execute(vs_src);
    const std::array<float,4> w0_f={std::bit_cast<float>(w0_out[0]),std::bit_cast<float>(w0_out[1]),
                                    std::bit_cast<float>(w0_out[2]),std::bit_cast<float>(w0_out[3])};
    if(!std::isfinite(w0_f[0])||!std::isfinite(w0_f[1])||!std::isfinite(w0_f[2])||!std::isfinite(w0_f[3])||
       w0_f[0]!=10.0f||w0_f[1]!=6.0f||w0_f[2]!=0.25f||w0_f[3]!=0.0f) {
      throw std::runtime_error("camera-plane w == 0 position produced NaN/Inf or wrong clip coords");
    }

    // Case 2: w == 1e-37f (10 / 1e-37 overflows float32) -> still finite homogeneous coords.
    constants[8]=10.0f; constants[9]=-5.0f; constants[10]=0.5f; constants[11]=1e-37f;
    ctx->UpdateSubresource(cb0.Get(),0,nullptr,constants.data(),0,0);
    auto tiny_out=execute(vs_src);
    for(uint32_t bits:tiny_out) {
      if(!std::isfinite(std::bit_cast<float>(bits)))
        throw std::runtime_error("tiny-w position overflowed to NaN/Inf");
    }
  }

  // Pixel-shader SV_Target NaN sanitization: Xenos EDRAM float targets have no NaN encoding;
  // translated ps_5_0 shader rendered to a 1x1 float target on WARP must flush NaN components to
  // 0.0 while preserving finite positive/negative HDR values.
  {
    const uint32_t ps_direct[]={0x1001,0x2000,0,
      0u|(1u<<15)|(15u<<16)|(50u<<26), 0,
      (0u<<24)|(1u<<30)|(2u<<16)};  // ADDv oC0, c[2], r[0]
    bf2n::ShaderInfo info;
    auto ps_src=bf2n::TranslateXenosShader(ps_direct,6,true,{},info);
    if(!info.ok) throw std::runtime_error(info.error);
    constexpr char vs_tri[]=
      "struct O{precise float4 p:SV_Position; float4 o[16]:TEXCOORD0; float4 pts:TEXCOORD16;};\n"
      "O vsMain(uint id:SV_VertexID){O o=(O)0; o.p=float4(id==1?3.0:-1.0,id==2?-3.0:1.0,0.5,1.0); return o;}\n";
    ComPtr<ID3DBlob> vs_code,ps_code,errors;
    Check(D3DCompile(vs_tri,sizeof(vs_tri)-1,nullptr,nullptr,nullptr,"vsMain","vs_5_0",
      bf2n::kShaderCompileFlags,0,&vs_code,&errors));
    auto hr=D3DCompile(ps_src.data(),ps_src.size(),nullptr,nullptr,nullptr,"main","ps_5_0",
      bf2n::kShaderCompileFlags,0,&ps_code,&errors);
    if(FAILED(hr)&&errors) std::fputs(static_cast<const char*>(errors->GetBufferPointer()),stderr);
    Check(hr);
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps;
    Check(dev->CreateVertexShader(vs_code->GetBufferPointer(),vs_code->GetBufferSize(),nullptr,&vs));
    Check(dev->CreatePixelShader(ps_code->GetBufferPointer(),ps_code->GetBufferSize(),nullptr,&ps));

    D3D11_TEXTURE2D_DESC td{}; td.Width=1; td.Height=1; td.MipLevels=1; td.ArraySize=1;
    td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT; td.SampleDesc.Count=1;
    td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> rt,rt_read; ComPtr<ID3D11RenderTargetView> rtv;
    Check(dev->CreateTexture2D(&td,nullptr,&rt));
    Check(dev->CreateRenderTargetView(rt.Get(),nullptr,&rtv));
    td.BindFlags=0; td.Usage=D3D11_USAGE_STAGING; td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Check(dev->CreateTexture2D(&td,nullptr,&rt_read));

    constants[8]=std::numeric_limits<float>::quiet_NaN();
    constants[9]=2.5f;
    constants[10]=-1.25f;
    constants[11]=std::numeric_limits<float>::quiet_NaN();
    state[244]=7;     // xsys[3].x = alpha test ALWAYS
    sf(16,1.0f);      // xsys[4].x = 1.0f (color0 exponent bias)
    ctx->UpdateSubresource(cb0.Get(),0,nullptr,constants.data(),0,0);
    ctx->UpdateSubresource(cb1.Get(),0,nullptr,state.data(),0,0);

    const float sentinel[4]={99.0f,99.0f,99.0f,99.0f};
    ctx->ClearRenderTargetView(rtv.Get(),sentinel);
    D3D11_VIEWPORT vp{0,0,1,1,0,1};
    ctx->RSSetViewports(1,&vp);
    ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.Get(),nullptr,0);
    ctx->PSSetShader(ps.Get(),nullptr,0);
    ctx->PSSetConstantBuffers(0,1,cb0.GetAddressOf());
    ctx->PSSetConstantBuffers(1,1,cb1.GetAddressOf());
    ctx->Draw(3,0);
    ctx->CopyResource(rt_read.Get(),rt.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(ctx->Map(rt_read.Get(),0,D3D11_MAP_READ,0,&mapped));
    std::array<uint32_t,4> ps_out{}; std::memcpy(ps_out.data(),mapped.pData,16);
    ctx->Unmap(rt_read.Get(),0);
    if(ps_out[0]!=std::bit_cast<uint32_t>(0.0f)||
       ps_out[1]!=std::bit_cast<uint32_t>(2.5f)||
       ps_out[2]!=std::bit_cast<uint32_t>(-1.25f)||
       ps_out[3]!=std::bit_cast<uint32_t>(0.0f)) {
      throw std::runtime_error("PS SV_Target NaN sanitization failed");
    }
  }

  std::printf("PASS: %u translated position permutations, homogeneous w==0/tiny-w, and PS NaN flush verified on WARP\n",cases);
  return 0;
 } catch(const std::exception& e) { std::fprintf(stderr,"FAIL: %s\n",e.what()); return 1; }
}
