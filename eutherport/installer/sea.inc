// Atlantis scene inside the provisioner's framebuffer renderer. The original
// video-out, QR and pad implementations remain shared with EutherPort.
namespace {
std::vector<uint32_t> seabed;
}
void LoadAtlantisScene(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    seabed.resize(CracktroUi::kWidth * CracktroUi::kHeight);
    if (fread(seabed.data(), 4, seabed.size(), f) != seabed.size()) seabed.clear();
    fclose(f);
}

void CracktroUi::DrawFrameToBuffer(uint32_t* fb, const GameManifest& manifest, SharedProvisionerState& state) {
    const double t = frame_index_ / 60.;
    if (seabed.empty()) std::fill_n(fb, kWidth*kHeight, MakeBgra(4,28,40));
    else {
        for (int y=0; y<kHeight; ++y) {
            const int wave = static_cast<int>(2.7*std::sin(y*.036 + t*1.1) + 1.8*std::sin(y*.017 - t*.7));
            const uint32_t* src = seabed.data() + kWidth*y;
            auto* row = fb + kWidth*y;
            int left = std::max(0, -wave), right = std::max(0, wave);
            std::fill_n(row,left,src[0]);
            std::copy_n(src + right,kWidth-left-right,row + left);
            std::fill_n(row+kWidth-right,right,src[kWidth-1]);
        }
    }
    for (size_t i=0; i<70; ++i) {
        const auto& s = stars_[i];
        const int x = int((s.x+1)*kWidth*.5 + 13*std::sin(t*.38 + s.y*12));
        const int y = kHeight - int(std::fmod((s.y+1)*kHeight + t*(7+16*s.z),double(kHeight)));
        BlendRect(fb,x,y,2,2,MakeBgra(184,234,216),100);
    }
    std::lock_guard<std::mutex> lock(state.mu);
    const auto ivory=MakeBgra(248,236,202), aqua=MakeBgra(151,221,202);
    BlendRect(fb,55,225,735,305,MakeBgra(3,24,32),202);
    if (state.provisioning_done) {
        DrawText(fb,87,302,"Spelpaketet är klart",3,ivory);
        DrawText(fb,87,372,"Öppna Package Installer och välj",2,aqua);
        DrawText(fb,87,410,manifest.ready_package,2,ivory);
    } else {
        int step = std::min(7, 234 / std::max(1,qr_.size+8));
        FillRect(fb,83,257,(qr_.size+8)*step,(qr_.size+8)*step,0xffffffff);
        DrawQrCode(fb,83+2*step,257+2*step,step);
        DrawText(fb,335,284,"Öppna i webbläsaren",2,ivory);
        DrawText(fb,335,338,state.url,state.url.size()>25?1:2,aqua);
        DrawText(fb,335,394,"Eller använd IP-adressen",2,ivory);
        const auto port=state.url.find(':',7);
        DrawText(fb,335,435,state.local_ip+(port==std::string::npos?"":state.url.substr(port)),2,aqua);
    }
    BlendRect(fb,55,567,1170,101,MakeBgra(3,24,32),220);
    std::string status="Välj din skiva i webbläsaren";
    if (state.phase==ProvisionerPhase::kReceivingFile) status=state.current_file;
    if (state.phase==ProvisionerPhase::kBuildingFpkg) status="Monterar spelpaketet";
    if (state.phase==ProvisionerPhase::kComplete) status="Klart";
    if (state.phase==ProvisionerPhase::kError) status=state.error_message;
    DrawText(fb,78,588,status.substr(0,51),2,ivory);
    DrawText(fb,959,588,state.audio_muted?"Triangel: ljud av":"Triangel: ljud på",1,aqua);
    const auto& v=state.verification;
    char verified[64];
    std::snprintf(verified,sizeof(verified),"%zu / %zu filer",v.verified_count,v.required_count);
    DrawText(fb,78,634,verified,1,aqua);
    const double progress=state.provisioning_done?1.:double(v.verified_count)/std::max<size_t>(1,v.required_count);
    FillRect(fb,258,632,932,6,MakeBgra(34,65,68));
    FillRect(fb,258,632,int(progress*932),6,aqua);
}
