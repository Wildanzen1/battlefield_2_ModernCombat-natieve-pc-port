// Game-free D3D11 WARP regression for EmitTfetch guest texture dimensions (xtexsize):
// 1) Scaled resolve targets (host 4x4 vs guest 2x2 fetch constant) sampled with unnormalized
//    guest coordinates (denorm = 1) must normalize by guest size (2x2), not host SRV size (4x4).
// 2) Stacked 2D textures bound to 3D tfetch slots (1x1x1 dummy Texture3D on xt0, real slices on
//    xt0a) must use guest width/height/slices from xf rather than xt0.GetDimensions() (1x1x1).
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include "../project/src/native_gpu/xenos_hlsl.h"
#include "../project/src/native_gpu/shader_compile.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

using Microsoft::WRL::ComPtr;

static void Check(HRESULT hr, const char* what = "D3D failure") {
  if (FAILED(hr)) throw std::runtime_error(what);
}

static std::string BuildTfetchCs(uint32_t op, uint32_t dim, bool denorm, int off_z = 0) {
  const uint32_t src_swz = 0u | (1u << 2) | (2u << 4);
  const uint32_t dst_swz = 0u | (1u << 3) | (2u << 6) | (3u << 9);
  const uint32_t oz = uint32_t(off_z) & 31u;
  const uint32_t ucode[6] = {
      0x00011001u,
      0x00002000u,
      0u,
      (op & 31u) | (1u << 12) | ((denorm ? 1u : 0u) << 25) | (src_swz << 26),
      dst_swz,
      ((dim & 3u) << 14) | (oz << 26),
  };
  bf2n::ShaderInfo info;
  std::string source = bf2n::TranslateXenosShader(ucode, 6, false, {}, info);
  if (!info.ok) throw std::runtime_error(info.error);

  const std::string init = "r[0].x = float(vid);";
  auto at = source.find(init);
  if (at == std::string::npos) throw std::runtime_error("missing vid init");
  source.replace(at, init.size(), "r[0] = c[0];");

  const std::string ret = "return xo;";
  at = source.find(ret);
  if (at == std::string::npos) throw std::runtime_error("missing return xo");
  source.insert(at, "xo.o[0] = r[1];\n  ");

  source += "\nRWStructuredBuffer<float4> result : register(u0);\n"
            "[numthreads(1,1,1)] void regressionMain(uint3 id : SV_DispatchThreadID) {\n"
            "  result[0] = main(0).o[0];\n"
            "}\n";
  return source;
}

int main() {
  try {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    Check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                            D3D11_SDK_VERSION, &dev, nullptr, &ctx),
          "D3D11CreateDevice WARP");

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> point_clamp;
    Check(dev->CreateSamplerState(&sd, &point_clamp), "CreateSamplerState");
    ctx->CSSetSamplers(0, 1, point_clamp.GetAddressOf());

    // Host 4x4 Texture2DArray representing a 2x2 guest resolve target at 2.0x internal scale.
    const float resolved_4x4[16] = {
        0.25f, 0.25f, 0.50f, 0.50f,
        0.25f, 0.25f, 0.50f, 0.50f,
        0.75f, 0.75f, 1.00f, 1.00f,
        0.75f, 0.75f, 1.00f, 1.00f,
    };
    D3D11_TEXTURE2D_DESC td2{};
    td2.Width = 4;
    td2.Height = 4;
    td2.MipLevels = 1;
    td2.ArraySize = 1;
    td2.Format = DXGI_FORMAT_R32_FLOAT;
    td2.SampleDesc.Count = 1;
    td2.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init2d{resolved_4x4, 4 * sizeof(float), sizeof(resolved_4x4)};
    ComPtr<ID3D11Texture2D> tex_resolved;
    ComPtr<ID3D11ShaderResourceView> srv_resolved;
    Check(dev->CreateTexture2D(&td2, &init2d, &tex_resolved));
    D3D11_SHADER_RESOURCE_VIEW_DESC sv2{};
    sv2.Format = td2.Format;
    sv2.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    sv2.Texture2DArray.MipLevels = 1;
    sv2.Texture2DArray.ArraySize = 1;
    Check(dev->CreateShaderResourceView(tex_resolved.Get(), &sv2, &srv_resolved));

    // 1x1x1 dummy Texture3D (black_3d_) + 2x2x4 stacked Texture2DArray.
    const float dummy_val = 0.0f;
    D3D11_TEXTURE3D_DESC td3{};
    td3.Width = td3.Height = td3.Depth = 1;
    td3.MipLevels = 1;
    td3.Format = DXGI_FORMAT_R32_FLOAT;
    td3.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init3d{&dummy_val, sizeof(float), sizeof(float)};
    ComPtr<ID3D11Texture3D> tex_dummy3d;
    ComPtr<ID3D11ShaderResourceView> srv_dummy3d;
    Check(dev->CreateTexture3D(&td3, &init3d, &tex_dummy3d));
    Check(dev->CreateShaderResourceView(tex_dummy3d.Get(), nullptr, &srv_dummy3d));

    float slices_data[4][4];
    D3D11_SUBRESOURCE_DATA init_slices[4]{};
    for (int s = 0; s < 4; ++s) {
      for (int i = 0; i < 4; ++i) slices_data[s][i] = float((s + 1) * 10);
      init_slices[s] = {slices_data[s], 2 * sizeof(float), 4 * sizeof(float)};
    }
    td2.Width = 2;
    td2.Height = 2;
    td2.ArraySize = 4;
    ComPtr<ID3D11Texture2D> tex_stacked;
    ComPtr<ID3D11ShaderResourceView> srv_stacked;
    Check(dev->CreateTexture2D(&td2, init_slices, &tex_stacked));
    sv2.Texture2DArray.ArraySize = 4;
    Check(dev->CreateShaderResourceView(tex_stacked.Get(), &sv2, &srv_stacked));

    D3D11_BUFFER_DESC uav_desc{};
    uav_desc.ByteWidth = 16;
    uav_desc.StructureByteStride = 16;
    uav_desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    uav_desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    ComPtr<ID3D11Buffer> output, readback;
    Check(dev->CreateBuffer(&uav_desc, nullptr, &output));
    uav_desc.BindFlags = uav_desc.MiscFlags = uav_desc.StructureByteStride = 0;
    uav_desc.Usage = D3D11_USAGE_STAGING;
    uav_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Check(dev->CreateBuffer(&uav_desc, nullptr, &readback));
    ComPtr<ID3D11UnorderedAccessView> uav;
    Check(dev->CreateUnorderedAccessView(output.Get(), nullptr, &uav));
    ctx->CSSetUnorderedAccessViews(0, 1, uav.GetAddressOf(), nullptr);

    auto make_cb = [&](const void* data, UINT bytes) {
      D3D11_BUFFER_DESC bd{};
      bd.ByteWidth = bytes;
      bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      D3D11_SUBRESOURCE_DATA sub{data, 0, 0};
      ComPtr<ID3D11Buffer> b;
      Check(dev->CreateBuffer(&bd, &sub, &b));
      return b;
    };

    auto run_cs = [&](const std::string& hlsl, const std::array<float, 4>& c0,
                      const std::array<uint32_t, 6>& xf0) {
      std::array<float, 1024> consts{};
      std::memcpy(consts.data(), c0.data(), 16);
      std::array<uint32_t, 264> st{};
      // xf starts at offset 8 + 32 = 40 uint32s in XState (xb[2] = 8, xl[8] = 32).
      std::memcpy(&st[40], xf0.data(), 24);
      float one = 1.0f, two = 2.0f;
      std::memcpy(&st[232 + 0], &one, 4);
      std::memcpy(&st[232 + 2], &one, 4);
      std::memcpy(&st[232 + 4], &one, 4);
      std::memcpy(&st[232 + 6], &two, 4);
      std::memcpy(&st[232 + 7], &two, 4);
      st[240] = 4;

      auto cb0 = make_cb(consts.data(), sizeof(consts));
      auto cb1 = make_cb(st.data(), sizeof(st));
      ctx->CSSetConstantBuffers(0, 1, cb0.GetAddressOf());
      ctx->CSSetConstantBuffers(1, 1, cb1.GetAddressOf());

      ComPtr<ID3DBlob> code, errors;
      HRESULT hr = D3DCompile(hlsl.data(), hlsl.size(), nullptr, nullptr, nullptr,
                              "regressionMain", "cs_5_0", bf2n::kShaderCompileFlags, 0, &code,
                              &errors);
      if (FAILED(hr) && errors)
        std::fputs(static_cast<const char*>(errors->GetBufferPointer()), stderr);
      Check(hr, "D3DCompile");
      ComPtr<ID3D11ComputeShader> cs;
      Check(dev->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &cs));
      ctx->CSSetShader(cs.Get(), nullptr, 0);
      ctx->Dispatch(1, 1, 1);
      ctx->CopyResource(readback.Get(), output.Get());
      D3D11_MAPPED_SUBRESOURCE mapped{};
      Check(ctx->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped));
      std::array<float, 4> out{};
      std::memcpy(out.data(), mapped.pData, 16);
      ctx->Unmap(readback.Get(), 0);
      return out;
    };

    constexpr uint32_t kSwzIdentity = (0u << 1) | (1u << 4) | (2u << 7) | (3u << 10);

    // Case 1: 2x2 guest resolve target upscaled to 4x4 on host, unnormalized guest coord (1.5, 1.5).
    {
      ID3D11ShaderResourceView* srvs[2] = {nullptr, srv_resolved.Get()};
      ctx->CSSetShaderResources(0, 2, srvs);
      const std::array<uint32_t, 6> xf = {
          2u,                      // type = 2
          36u,                     // fmt = 36 (32_FLOAT)
          1u | (1u << 13),         // guest 2x2
          kSwzIdentity,
          0u,
          1u << 9,                 // fdim = 1 (2D)
      };
      auto got = run_cs(BuildTfetchCs(1, 1, true), {1.5f, 1.5f, 0.0f, 0.0f}, xf);
      if (std::fabs(got[0] - 1.00f) > 1e-5f) {
        std::fprintf(stderr, "FAIL scaled resolve denorm tfetch2D: got %.6f expected 1.00\n", got[0]);
        return 1;
      }
    }

    // Case 2: 2x2x4 stacked 2D texture bound to 3D slot (dummy 1x1x1 on t1, real array on t17).
    {
      ID3D11ShaderResourceView* t1 = srv_dummy3d.Get();
      ID3D11ShaderResourceView* t17 = srv_stacked.Get();
      ctx->CSSetShaderResources(1, 1, &t1);
      ctx->CSSetShaderResources(1 + bf2n::kStackedSrvBase, 1, &t17);
      const std::array<uint32_t, 6> xf = {
          2u,                                  // type = 2
          36u | (1u << 10),                    // fmt = 36, stacked = 1
          1u | (1u << 13) | (3u << 26),        // guest 2x2, 4 stacked slices
          kSwzIdentity,
          0u,
          1u << 9,                             // fdim = 1 (2D stacked)
      };
      // Unnormalized (0.5, 0.5, 1.5) + OffsetZ = +1.0 (off_z = 2) -> slice 2 (value 30.0).
      auto got_fetch = run_cs(BuildTfetchCs(1, 2, true, 2), {0.5f, 0.5f, 1.5f, 0.0f}, xf);
      if (std::fabs(got_fetch[0] - 30.0f) > 1e-4f) {
        std::fprintf(stderr, "FAIL stacked 2D tfetch3D: got %.6f expected 30.0\n", got_fetch[0]);
        return 1;
      }
      // getWeights (op = 19) at normalized z = 0.575 -> frac(0.575 * 4 - 0.5) = frac(1.8) = 0.8.
      auto got_weights = run_cs(BuildTfetchCs(19, 2, false), {0.5f, 0.5f, 0.575f, 0.0f}, xf);
      if (std::fabs(got_weights[2] - 0.8f) > 1e-4f) {
        std::fprintf(stderr, "FAIL stacked 2D getWeights3D: got %.6f expected 0.8\n", got_weights[2]);
        return 1;
      }
    }

    std::puts("PASS: EmitTfetch guest dimensions (scaled resolve denorm + stacked 2D tfetch3D/getWeights)");
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL: %s\n", e.what());
    return 1;
  }
}
