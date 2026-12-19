#include "machina/machina.hpp"
#include "primitive/event_pipeline.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace simulacrum::machina;
namespace fs = std::filesystem;
void require(bool ok, const std::string& what) { if (!ok) throw std::runtime_error("TEST FAILED: " + what); }
ModelConfig stt_config(std::string path) { ModelConfig c; c.modality=Modality::Stt; c.backend="sherpa_onnx"; c.path=std::move(path); return c; }
ModelConfig tts_config(std::string path, std::string tokens) { ModelConfig c; c.modality=Modality::Tts; c.backend="sherpa_onnx"; c.path=std::move(path); c.backend_options("sherpa_onnx")["tokens_path"]=std::move(tokens); return c; }
GenerateRequest tts_request(std::string text) { GenerateRequest r; r.input=TextInput{std::move(text),{}, {}}; return r; }
GenerateRequest pcm_request() { GenerateRequest r; AudioInput a; a.audio.samples={0,0,0,0}; a.audio.sample_rate=16000; r.input=std::move(a); return r; }
void test_contracts(const fs::path& tmp) {
    const auto stt_json=tmp/"stt.json";
    { std::ofstream f(stt_json); f << R"({"modality":"stt","backend":"sherpa_onnx","path":"/models/whisper-id","threads":2,"params":{"language":"id","task":"transcribe","decoding_method":"greedy_search","max_active_paths":4,"enable_vad":true,"vad_threshold":0.6},"backends":{"sherpa_onnx":{"model_type":"whisper","vad_model_path":"/models/vad.onnx","provider":"cpu"}}})"; }
    auto stt=load_model_config(stt_json.string());
    const OptionView stt_options = static_cast<const ModelConfig&>(stt).backend_options("sherpa_onnx");
    require(stt.modality==Modality::Stt && stt_options.get_string("model_type")=="whisper" && stt.stt_params().enable_vad,"STT config roundtrip");
    const auto tts_json=tmp/"tts.json";
    { std::ofstream f(tts_json); f << R"({"modality":"tts","backend":"sherpa_onnx","path":"/models/vits.onnx","params":{"default_speaker_id":0,"default_speed":1.1},"backends":{"sherpa_onnx":{"model_type":"vits","tokens_path":"/models/tokens.txt","data_dir":"/models/espeak","noise_scale":0.5,"noise_scale_w":0.8,"length_scale":1.0,"provider":"cpu"}}})"; }
    auto tts=load_model_config(tts_json.string());
    const OptionView tts_options = static_cast<const ModelConfig&>(tts).backend_options("sherpa_onnx");
    require(tts.modality==Modality::Tts && tts_options.get_string("model_type")=="vits" && tts_options.get_double("noise_scale")==0.5,"TTS config roundtrip");

    Machina engine; MachinaConfig env; env.default_backends.stt="sherpa_onnx"; env.default_backends.tts="sherpa_onnx"; engine.configure(ConfigSource<MachinaConfig>(env));
    for (auto modality : {Modality::Llm,Modality::Embedding}) { ModelConfig c; c.modality=modality;c.backend="sherpa_onnx";c.path="/models/x";auto r=engine.generate(ConfigSource<ModelConfig>(c),tts_request("hi"));require(!r&&r.status==OperationStatus::ErrorUnsupportedModality,"unsupported modality"); }
    { auto r=engine.generate(ConfigSource<ModelConfig>(stt_config("/models/absent")),GenerateRequest{}); require(!r&&r.status==OperationStatus::ErrorInvalidInput,"empty request"); }
    { GenerateRequest r; AudioInput a; a.wav_path=(tmp/"absent.wav").string();r.input=std::move(a);auto x=engine.generate(ConfigSource<ModelConfig>(stt_config("/models/no-model")),r);require(!x&&x.status==OperationStatus::ErrorModelNotFound,"missing STT model"); }
    { auto c=stt_config((tmp/"missing-stt").string());auto r=engine.generate(ConfigSource<ModelConfig>(c),pcm_request());require(!r&&r.status==OperationStatus::ErrorModelNotFound,"missing STT model status"); }

    // Exercise input/speed preflight independently of model loading.
    { auto req=tts_request("hello");req.options.speed=0.0f;auto prepared=EventPipeline::prepare(1,0,tts_config("/models/x.onnx","/models/tokens.txt"),env,req,ModelCapabilities{});require(!prepared&&prepared.status==OperationStatus::ErrorInvalidInput,"invalid TTS speed"); }
    { auto req=tts_request("");auto prepared=EventPipeline::prepare(1,0,tts_config("/models/x.onnx","/models/tokens.txt"),env,req,ModelCapabilities{});require(!prepared&&prepared.status==OperationStatus::ErrorInvalidInput,"empty TTS text"); }
    { auto c=tts_config("/models/no-tts.onnx","/models/no-tokens.txt");auto r=engine.generate(ConfigSource<ModelConfig>(c),tts_request("hello"));require(!r&&r.status==OperationStatus::ErrorModelNotFound,"missing TTS model/tokens"); }
    { auto c=ModelConfig{};c.modality=Modality::Tts;c.backend="sherpa_onnx";c.path="/models/x.onnx";auto r=engine.generate(ConfigSource<ModelConfig>(c),tts_request("hello"));require(!r&&r.status==OperationStatus::ErrorInvalidConfig,"TTS requires tokens"); }
    const std::vector<std::pair<std::string,OptionValue>> bad_stt{{"model_type",std::string("unknown")},{"model_type",int64_t{1}},{"provider",std::string("")},{"unknown",true}};
    for (const auto& p:bad_stt) { auto c=stt_config("/models/no-model");c.backend_options("sherpa_onnx")[p.first]=p.second;auto r=engine.generate(ConfigSource<ModelConfig>(c),pcm_request());require(!r&&r.status==OperationStatus::ErrorInvalidConfig,"invalid STT option: "+p.first); }
    const std::vector<std::pair<std::string,OptionValue>> bad_tts{{"model_type",std::string("unknown")},{"model_type",std::string("kokoro")},{"model_type",std::string("matcha")},{"noise_scale",-0.1},{"noise_scale_w",-0.1},{"length_scale",0.0},{"length_scale",std::string("fast")},{"provider",std::string("")},{"unknown",true}};
    for (const auto& p:bad_tts) { auto c=tts_config("/models/no-model.onnx","/models/tokens.txt");c.backend_options("sherpa_onnx")[p.first]=p.second;auto r=engine.generate(ConfigSource<ModelConfig>(c),tts_request("hello"));require(!r&&r.status==OperationStatus::ErrorInvalidConfig,"invalid TTS option: "+p.first); }
    engine.shutdown(); std::cout << "PASS: sherpa_onnx option & contract validation\n";
}
} // namespace
int main() {
    const auto id=std::chrono::steady_clock::now().time_since_epoch().count();const auto tmp=fs::temp_directory_path()/("machina-sherpa-"+std::to_string(id));
    try { fs::create_directories(tmp);test_contracts(tmp);fs::remove_all(tmp); } catch(const std::exception& e){fs::remove_all(tmp);std::cerr<<e.what()<<'\n';return 1;}
    const char* stt_cfg=std::getenv("SIMULACRUM_SHERPA_STT_CONFIG");const char* wav=std::getenv("SIMULACRUM_SHERPA_STT_WAV");const char* tts_cfg=std::getenv("SIMULACRUM_SHERPA_TTS_CONFIG");
    const bool run_stt=stt_cfg&&*stt_cfg&&wav&&*wav;const bool run_tts=tts_cfg&&*tts_cfg;
    if(!run_stt&&!run_tts){std::cout<<"SKIP: set SIMULACRUM_SHERPA_STT_CONFIG + SIMULACRUM_SHERPA_STT_WAV or SIMULACRUM_SHERPA_TTS_CONFIG for live inference\n";return 77;}
    try { Machina engine;MachinaConfig env;env.default_backends.stt="sherpa_onnx";env.default_backends.tts="sherpa_onnx";engine.configure(ConfigSource<MachinaConfig>(env));
        if(run_stt){GenerateRequest r;AudioInput a;a.wav_path=wav;r.input=std::move(a);r.options.collect_metrics=true;auto out=engine.generate(ConfigSource<ModelConfig>(std::string(stt_cfg)),r);require(out.ok()&&out.value.as_transcript(),"live STT failed: "+out.error_message);std::cout<<"STT: "<<out.value.as_transcript()->text<<'\n';}
        if(run_tts){auto r=tts_request("Halo, ini uji sintesis suara.");r.options.collect_metrics=true;size_t chunks=0;r.on_event=[&](const GenerateEvent& e){if(e.kind==EventKind::AudioChunk)++chunks;};auto out=engine.generate(ConfigSource<ModelConfig>(std::string(tts_cfg)),r);require(out.ok()&&out.value.as_audio()&&!out.value.as_audio()->audio.empty()&&chunks>0,"live TTS failed: "+out.error_message);std::cout<<"TTS samples: "<<out.value.as_audio()->audio.samples.size()<<" @ "<<out.value.as_audio()->audio.sample_rate<<" Hz\n";}
        engine.shutdown();std::cout<<"PASS: sherpa_onnx live inference smoke test\n";return 0;
    }catch(const std::exception& e){std::cerr<<"Live smoke test exception: "<<e.what()<<'\n';return 1;}
}
