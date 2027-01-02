#include "test.h"
#include "host/bc1_encode.h"
#include "../../tools/me_texture_sample.h"
#include "../../tools/diffuse_budget.h"
#include "../../tools/packed_image.h"
#include "../../tools/me_path_view.h"
#include <filesystem>
#include "temp_dir.h"

using namespace amr;
TEST(me_phase2a_transfer) {
    for (int i=0; i<=255; ++i) {
        float x = i/255.f;
        auto code = uint8_t(std::lround(255 * linear_to_srgb(x)));
        CHECK_NEAR(me::pc_srgb_sample(code), x, 1.2/255);
        CHECK_NEAR(me::pc_srgb_sample(code), vita::xbox_gamma_to_linear_fast(vita::xbox_linear_to_gamma(x)), 2.0/255);
    }
    for (bool hw : {false,true}) {
        auto image = encode_linear_bc1("test", std::vector<float>(48,.02f),4,4,
                                      hw ? linear_to_srgb : vita::xbox_linear_to_gamma);
        amrtest::TempDir temp("me-transfer-XXXXXX");
        auto file = std::filesystem::path(temp.path) / "image.vtex";
        std::string why;
        CHECK(write_vita_texture(image,file.string(),&why));
        auto packed = vita::packing::prepare(file);
        TextureData read;
        CHECK(read_vita_texture(file.string(), &read, &why));
        vita::TexturePack writer,reader;
        writer.entries.push_back(packed.texture);
        writer.names=vita::TexturePack::names_key({"image.vtex"});
        std::vector<uint8_t> payload[2]={packed.bytes,{}};
        const auto pack_path=temp.path+"/textures.vtp";
        CHECK(writer.write(pack_path,payload,why));
        CHECK(reader.open(pack_path,why));
        if (reader.entries.size()!=1) { CHECK(false); return; }
        CHECK_EQ(reader.entries.front().flags,hw ? 5 : 1);
        std::vector<uint8_t> uploaded(packed.bytes.size());
        CHECK(reader.upload(pack_path,0,uploaded.data(),uploaded.size(),nullptr,0,why));
        CHECK(uploaded==packed.bytes);
        CHECK_EQ(packed.texture.flags, hw ? 5 : 1);
        CHECK_EQ(read.hardware_srgb,hw);
        CHECK_EQ(read.shader_gamma(),!hw);
        std::vector<uint8_t> pixels;
        CHECK(decode_texture_mip(read.mips.front(),read.format,&pixels,&why));
        for (int c=0;c<3;++c) {
            float v=hw ? me::pc_srgb_sample(pixels[c]) : vita::xbox_gamma_to_linear_fast(pixels[c]/255.f);
            CHECK_NEAR(v,.02f,2./255);
        }
    }
}

TEST(me_phase2a_budget) {
    using namespace amr::diffuse;
    std::vector<Step> steps = {{"a","b",256,10,20,1,100},{"b","c",512,20,40,4,100},
                               {"d","e",256,10,20,2,100}};
    std::map<std::string,Image> images = {{"a",{1,10}},{"d",{1,10}}};
    auto plan=select(steps,images,[](auto& trial) {
        unsigned bytes=0;
        for (auto& pair:trial) bytes+=pair.second.bytes;
        return bytes<=40;
    });
    CHECK_EQ(plan.size(),2u);
    CHECK(!plan.empty() && plan.front().from=="d");
    CHECK(!plan.empty() && plan.back().to=="b");
    plan=select(steps,images,[](auto&){return true;});
    CHECK_EQ(plan.size(),3u);
    CHECK(!plan.empty() && plan.back().target==512);
    CHECK(select(steps,images,[](auto&){return false;}).empty());
}

TEST(me_phase2a_filter_order_and_alpha) {
    using namespace amr::me::path_view;
    TextureData t;
    t.format=TextureFormat::A8R8G8B8;
    t.srgb=true;
    TextureMip mip;
    mip.width=mip.height=2;
    mip.data={0,0,0,0, 255,255,255,255, 0,0,0,0, 255,255,255,255};
    t.mips.push_back(mip);
    for (bool hw : {false,true}) {
        t.hardware_srgb=hw;
        Chain c;
        std::string why;
        CHECK(read_chain(t,&c,&why));
        if (c.levels.empty()) return;
        float rgba[4];
        c.bilinear(c.levels.front(),.5f,.5f,rgba);
        CHECK_NEAR(rgba[3],.5f,1e-6);
        CHECK_NEAR(c.srgb ? decode_srgb(rgba[0]) : rgba[0],hw ? .5f : decode_srgb(.5f),1e-6);
    }
    // A non-endpoint tap distinguishes decoding each tap from skipping the transfer.
    t.mips[0].data[0]=t.mips[0].data[1]=t.mips[0].data[2]=128;
    t.mips[0].data[3]=128;
    Chain c;
    std::string why;
    CHECK(read_chain(t,&c,&why));
    if (c.levels.empty()) return;
    float rgba[4];
    c.bilinear(c.levels.front(),.5f,.25f,rgba);
    CHECK_NEAR(rgba[0],(.2158605f+1)*.5f,1e-6);
    CHECK_NEAR(rgba[3],(128.f/255+1)*.5f,1e-6);
}

TEST(me_phase2a_shared_residency) {
    using namespace amr::diffuse;
    std::map<std::string,Image> images = {{"low",{1,10}},{"high",{2,20}}};
    auto plan=select({{"low","high",256,10,20,1,1}},images,[](auto& trial) {
        return trial.size()==1 && trial.at("high").sets==3 && trial.at("high").bytes==20;
    });
    CHECK_EQ(plan.size(),1u);
}
