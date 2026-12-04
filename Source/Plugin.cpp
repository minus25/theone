#include <juce_audio_utils/juce_audio_utils.h>
#include <cmath>
#include <cstring>

#include <zstd.h>
#include <functional>
#include <limits>
namespace presetdecode {
struct Reader {
 const juce::uint8*p;size_t n,pos=0;
 juce::uint64 arg(int a){if(a<24)return a;int z=a==24?1:a==25?2:a==26?4:a==27?8:0;if(!z||z>n-pos){pos=n;return 0;}juce::uint64 v=0;while(z--)v=(v<<8)|p[pos++];return v;}
 Reader(const void*d,size_t z):p((const juce::uint8*)d),n(z){}
 juce::var get(int depth=0){if(depth>40||pos>=n)return {};const int h=p[pos++];const int m=h>>5,a=h&31;
 if(m==0)return (juce::int64)arg(a);if(m==1)return (juce::int64)(-1-(juce::int64)arg(a));
 if(m==2||m==3){auto z=arg(a);if(z>n-pos||z>8*1024*1024){pos=n;return {};}if(m==3){auto v=juce::String::fromUTF8((const char*)p+pos,(int)z);pos+=z;return v;}juce::String v;for(size_t i=0;i<z;++i)v+=juce::String::toHexString((int)p[pos+i]).paddedLeft('0',2);pos+=z;return v;}
 if(m==4){auto z=arg(a);if(z>100000){pos=n;return {};}juce::Array<juce::var>v;while(z--&&pos<n)v.add(get(depth+1));return juce::var(v);}
 if(m==5){auto z=arg(a);if(z>100000){pos=n;return {};}auto*o=new juce::DynamicObject();while(z--&&pos<n){auto k=get(depth+1),v=get(depth+1);o->setProperty(k.toString(),v);}return juce::var(o);}
 if(m==6){arg(a);return get(depth+1);}if(m==7){if(a==20)return false;if(a==21)return true;if(a==22||a==23)return {};if(a==26&&n-pos>=4){juce::uint32 b=0;for(int i=0;i<4;++i)b=(b<<8)|p[pos++];float v;std::memcpy(&v,&b,4);return std::isfinite(v)?juce::var((double)v):juce::var();}if(a==27&&n-pos>=8){juce::uint64 b=0;for(int i=0;i<8;++i)b=(b<<8)|p[pos++];double v;std::memcpy(&v,&b,8);return std::isfinite(v)?juce::var(v):juce::var();}}return {};}
};
double num(const juce::var&v){if(v.isString())return v.toString().getDoubleValue();if(v.isDouble())return (double)v;if(v.isInt())return (int)v;if(v.isInt64())return (juce::int64)v;return std::numeric_limits<double>::quiet_NaN();}
}

class SynthVoice final : public juce::SynthesiserVoice {
public:
 explicit SynthVoice(juce::AudioProcessorValueTreeState& s):state(s){}
 bool canPlaySound(juce::SynthesiserSound* s) override { return dynamic_cast<juce::SynthesiserSound*>(s)!=nullptr; }
 void startNote(int midi,float velocity,juce::SynthesiserSound*,int) override {
  for(auto& ph:phase)ph=0.0; level=velocity; env.setSampleRate(getSampleRate());
  juce::ADSR::Parameters p{state.getRawParameterValue("A")->load(),state.getRawParameterValue("DEC")->load(),state.getRawParameterValue("SUS")->load(),state.getRawParameterValue("R")->load()};
  env.setParameters(p); env.noteOn();
  hz=juce::MidiMessage::getMidiNoteInHertz(midi); noteAgeSeconds=0.0;
 }
 void stopNote(float,bool tail) override { env.noteOff(); if(!tail){env.reset();clearCurrentNote();} }
 void pitchWheelMoved(int) override {}
 void controllerMoved(int,int) override {}
 void renderNextBlock(juce::AudioBuffer<float>& b,int start,int count) override {
  auto sr=getSampleRate(); if(sr<=0)return;
  const auto det=state.getRawParameterValue("D")->load();
  const auto cut=state.getRawParameterValue("C")->load();
  const auto vol=state.getRawParameterValue("V")->load();
  const auto mode=state.getRawParameterValue("M")->load();
  const float mixes[4]={state.getRawParameterValue("MIX1")->load(),state.getRawParameterValue("MIX2")->load(),state.getRawParameterValue("MIX3")->load(),state.getRawParameterValue("MIX4")->load()};
  const float tunes[4]={state.getRawParameterValue("TUNE1")->load(),state.getRawParameterValue("TUNE2")->load(),state.getRawParameterValue("TUNE3")->load(),state.getRawParameterValue("TUNE4")->load()};
  const float pans[4]={state.getRawParameterValue("PAN1")->load(),state.getRawParameterValue("PAN2")->load(),state.getRawParameterValue("PAN3")->load(),state.getRawParameterValue("PAN4")->load()};
  const float resonance=state.getRawParameterValue("RES")->load();
  float mixSum=0.0f;for(float v:mixes)mixSum+=v;if(mixSum<0.0001f)mixSum=1.0f;
  float lp=0.0f;
  for(int i=0;i<count;++i){
   const float e=env.getNextSample(); if(!env.isActive()){clearCurrentNote();break;}
   const float drop=state.getRawParameterValue("PITCHDROP")->load();
   const float vib=state.getRawParameterValue("VIBRATE")->load();
   const float vibRate=state.getRawParameterValue("VIBRATE_RATE")->load();
   const double pitchMotion=-double(drop)*std::exp(-noteAgeSeconds*18.0)+double(vib)*std::sin(juce::MathConstants<double>::twoPi*double(vibRate)*noteAgeSeconds);
   const double f=(hz/sr)*std::pow(2.0,pitchMotion/12.0);
   noteAgeSeconds+=1.0/sr;
   auto saw=[](double p){return float(2.0*(p-std::floor(p+0.5)));};
   float x=0.0f;
   for(int o=0;o<4;++o){
    const double spread=(double(o)-1.5)*double(det)*0.00045;
    const double fo=f*std::pow(2.0,double(tunes[o])/12.0)*(1.0+spread);
    float v=saw(phase[o]);
    if(mode<0.5f)v=std::sin(float(juce::MathConstants<double>::twoPi*phase[o]));
    else if(mode<1.5f)v=0.78f*v+0.22f*std::sin(float(juce::MathConstants<double>::twoPi*phase[o]));
    x+=v*mixes[o]/mixSum;
    phase[o]+=fo;phase[o]-=std::floor(phase[o]);
   }
   if(mode>1.5f){const float sub=0.12f*std::sin(float(juce::MathConstants<double>::twoPi*phase[0]*0.5));x=0.92f*x+sub;}
   const float a=1.0f-std::exp(-2.0f*juce::MathConstants<float>::pi*cut/sr);
   lp+=a*(x-lp);
   const float resonant=lp+(x-lp)*resonance*0.22f;
   const float y=resonant*e*level*vol*0.22f;
   if(b.getNumChannels()==1)b.addSample(0,start+i,y);
   else {float left=0.0f,right=0.0f;for(int o=0;o<4;++o){const float sample=y*mixes[o]/mixSum;const float angle=(pans[o]+1.0f)*juce::MathConstants<float>::pi*0.25f;left+=sample*std::cos(angle);right+=sample*std::sin(angle);}b.addSample(0,start+i,left);b.addSample(1,start+i,right);}
  }
 }
private:
 juce::AudioProcessorValueTreeState& state; double phase[4]{0,0,0,0},hz=440,noteAgeSeconds=0.0; float level=0; juce::ADSR env;
};
class SynthSound final:public juce::SynthesiserSound{
public: bool appliesToNote(int)override{return true;} bool appliesToChannel(int)override{return true;}
};
class UniversalProcessor final:public juce::AudioProcessor{
public:
 juce::AudioProcessorValueTreeState state;
 UniversalProcessor():AudioProcessor(BusesProperties().withOutput("Output",juce::AudioChannelSet::stereo(),true)),
 state(*this,nullptr,"STATE",makeParams()){
  for(int i=0;i<16;++i)synth.addVoice(new SynthVoice(state)); synth.addSound(new SynthSound());
 }
 static juce::AudioProcessorValueTreeState::ParameterLayout makeParams(){
  using F=juce::AudioParameterFloat; juce::AudioProcessorValueTreeState::ParameterLayout p;
  p.add(std::make_unique<F>("V","Volume",0.05f,1.0f,0.65f));
  p.add(std::make_unique<F>("C","Filter",100.0f,18000.0f,9000.0f));
  p.add(std::make_unique<F>("D","Detune",0.0f,30.0f,12.0f));
  p.add(std::make_unique<F>("A","Attack",0.001f,2.0f,0.02f));
  p.add(std::make_unique<F>("DEC","Decay",0.01f,4.0f,0.12f));
  p.add(std::make_unique<F>("SUS","Sustain",0.0f,1.0f,0.75f));
  p.add(std::make_unique<F>("R","Release",0.03f,5.0f,0.8f));
  p.add(std::make_unique<juce::AudioParameterChoice>("M","Mode",juce::StringArray{"Emotional","Aggressive","Full"},2));
  p.add(std::make_unique<F>("MIX1","Oscillator 1 Mix",0.0f,1.0f,0.40f));
  p.add(std::make_unique<F>("MIX2","Oscillator 2 Mix",0.0f,1.0f,0.30f));
  p.add(std::make_unique<F>("MIX3","Oscillator 3 Mix",0.0f,1.0f,0.20f));
  p.add(std::make_unique<F>("MIX4","Oscillator 4 Mix",0.0f,1.0f,0.10f));
  p.add(std::make_unique<F>("REV","Reverb",0.0f,1.0f,0.12f));
  p.add(std::make_unique<F>("DEL","Delay",0.0f,1.0f,0.0f));
  p.add(std::make_unique<F>("DELTIME","Delay Time",0.05f,1.5f,0.35f));
  p.add(std::make_unique<F>("RES","Filter Resonance",0.0f,1.0f,0.0f));
  p.add(std::make_unique<F>("PITCHDROP","Pitch Drop",0.0f,24.0f,0.0f));
  p.add(std::make_unique<F>("VIBRATE","Vibrato Depth",0.0f,2.0f,0.0f));
  p.add(std::make_unique<F>("VIBRATE_RATE","Vibrato Rate",1.0f,12.0f,5.2f));
  for(int i=1;i<=4;++i){
   const auto suffix=juce::String(i);
   p.add(std::make_unique<F>("TUNE"+suffix,"Oscillator Tune "+suffix,-48.0f,48.0f,0.0f));
   p.add(std::make_unique<F>("PAN"+suffix,"Oscillator Pan "+suffix,-1.0f,1.0f,0.0f));
  }
  p.add(std::make_unique<juce::AudioParameterBool>("ARPON","Arpeggiator",false));
  p.add(std::make_unique<F>("ARPDIV","Arp Division",1.0f,64.0f,16.0f));
  p.add(std::make_unique<F>("ARPLEN","Arp Length",1.0f,16.0f,16.0f));
  for(int i=1;i<=16;++i){
   const auto suffix=juce::String(i);
   p.add(std::make_unique<F>("ARPSTEP"+suffix,"Arp Step "+suffix,-24.0f,24.0f,0.0f));
   p.add(std::make_unique<F>("ARPV"+suffix,"Arp Velocity "+suffix,0.0f,1.0f,1.0f));
  }
  return p;
 }
 const juce::String getName()const override{return "Universal Synth";}
 bool acceptsMidi() const override { return true; }
 bool producesMidi() const override { return false; }
 void prepareToPlay(double sr,int)override{synth.setCurrentPlaybackSampleRate(sr);reverb.reset();reverb.setSampleRate(sr);delayBuffer.setSize(2,juce::jmax(2,(int)(sr*2.0)));delayBuffer.clear();delayWritePosition=0;}
 void releaseResources()override{}
 bool isBusesLayoutSupported(const BusesLayout& l)const override{return l.getMainOutputChannelSet()==juce::AudioChannelSet::mono()||l.getMainOutputChannelSet()==juce::AudioChannelSet::stereo();}
 void processBlock(juce::AudioBuffer<float>& b,juce::MidiBuffer& m)override{
  juce::ScopedNoDenormals n;b.clear();
  juce::MidiBuffer renderMidi;
  const bool arpEnabled=state.getRawParameterValue("ARPON")->load()>0.5f;
  if(!arpEnabled){
   renderMidi.addEvents(m,0,b.getNumSamples(),0);
   if(arpCurrentNote>=0)renderMidi.addEvent(juce::MidiMessage::noteOff(1,arpCurrentNote),0);
   heldNotes.clear();heldVelocities.clear();arpCurrentNote=-1;arpSamplesRemaining=0;arpIndex=0;
  }else{
   for(const auto metadata:m){
    const auto msg=metadata.getMessage();
    if(msg.isNoteOn()){
     const int note=msg.getNoteNumber();
     if(!heldNotes.contains(note)){heldNotes.add(note);heldVelocities.add(msg.getFloatVelocity());}
    }else if(msg.isNoteOff()){
     for(int k=heldNotes.size()-1;k>=0;--k)if(heldNotes[k]==msg.getNoteNumber()){heldNotes.remove(k);heldVelocities.remove(k);}
    }else renderMidi.addEvent(msg,metadata.samplePosition);
   }
   if(heldNotes.isEmpty()){
    if(arpCurrentNote>=0)renderMidi.addEvent(juce::MidiMessage::noteOff(1,arpCurrentNote),0);
    arpCurrentNote=-1;arpSamplesRemaining=0;
   }else{
    double bpm=120.0;
    if(auto* ph=getPlayHead())if(auto position=ph->getPosition())if(auto hostBpm=position->getBpm())bpm=juce::jlimit(20.0,300.0,*hostBpm);
    const int division=juce::jlimit(1,64,(int)std::round(state.getRawParameterValue("ARPDIV")->load()));
    const int stepLength=juce::jmax(1,(int)(getSampleRate()*60.0/bpm*4.0/division));
    const int patternLength=juce::jlimit(1,16,(int)std::round(state.getRawParameterValue("ARPLEN")->load()));
    int pos=0;
    while(pos<b.getNumSamples()){
     if(arpSamplesRemaining<=0){
      if(arpCurrentNote>=0)renderMidi.addEvent(juce::MidiMessage::noteOff(1,arpCurrentNote),pos);
      const int step=arpIndex%patternLength;
      const int heldIndex=arpIndex%heldNotes.size();
      const int offset=(int)std::round(state.getRawParameterValue("ARPSTEP"+juce::String(step+1))->load());
      const int note=juce::jlimit(0,127,heldNotes[heldIndex]+offset);
      const float patternVelocity=state.getRawParameterValue("ARPV"+juce::String(step+1))->load();
      const float velocity=juce::jlimit(0.01f,1.0f,heldVelocities[heldIndex]*patternVelocity);
      renderMidi.addEvent(juce::MidiMessage::noteOn(1,note,velocity),pos);
      arpCurrentNote=note;++arpIndex;arpSamplesRemaining=stepLength;
     }
     const int advance=juce::jmin(b.getNumSamples()-pos,arpSamplesRemaining);
     pos+=advance;arpSamplesRemaining-=advance;
    }
   }
  }
  synth.renderNextBlock(b,renderMidi,0,b.getNumSamples());
  const float delayWet=state.getRawParameterValue("DEL")->load();
  const int delayLength=delayBuffer.getNumSamples();
  if(delayLength>1&&delayWet>0.0001f){
   const int delaySamples=juce::jlimit(1,delayLength-1,(int)(state.getRawParameterValue("DELTIME")->load()*getSampleRate()));
   for(int i=0;i<b.getNumSamples();++i){
    const int read=(delayWritePosition-delaySamples+delayLength)%delayLength;
    const float inL=b.getSample(0,i),inR=b.getNumChannels()>1?b.getSample(1,i):inL;
    const float dL=delayBuffer.getSample(0,read),dR=delayBuffer.getSample(1,read);
    delayBuffer.setSample(0,delayWritePosition,inL+dR*0.28f);
    delayBuffer.setSample(1,delayWritePosition,inR+dL*0.28f);
    b.setSample(0,i,inL+dL*delayWet*0.65f);
    if(b.getNumChannels()>1)b.setSample(1,i,inR+dR*delayWet*0.65f);
    delayWritePosition=(delayWritePosition+1)%delayLength;
   }
  }
  juce::Reverb::Parameters rp;rp.roomSize=0.65f;rp.damping=0.45f;rp.wetLevel=state.getRawParameterValue("REV")->load()*0.45f;rp.dryLevel=1.0f;rp.width=1.0f;rp.freezeMode=0.0f;reverb.setParameters(rp);
  if(b.getNumChannels()>=2&&rp.wetLevel>0.0001f)reverb.processStereo(b.getWritePointer(0),b.getWritePointer(1),b.getNumSamples());
  float peak=0.0f;for(int ch=0;ch<b.getNumChannels();++ch)for(int i=0;i<b.getNumSamples();++i)peak=juce::jmax(peak,std::abs(b.getSample(ch,i)));
  outputLevel.store(juce::jmax(outputLevel.load()*0.78f,peak*0.22f));
 }
 float getOutputLevel() const { return outputLevel.load(); }
 juce::AudioProcessorEditor* createEditor()override;
 bool hasEditor()const override{return true;}
 double getTailLengthSeconds()const override{return 5;}
 int getNumPrograms()override{return 1;} int getCurrentProgram()override{return 0;}
 void setCurrentProgram(int)override{} const juce::String getProgramName(int)override{return "Init";}
 void changeProgramName(int,const juce::String&)override{}
 void importPreset(const juce::File& file) {
  importMessage = "Import mislukt.";
  if (!file.existsAsFile() || file.getSize() <= 0 || file.getSize() > 64 * 1024 * 1024) { importMessage = "Bestand ontbreekt, is leeg of groter dan 64 MB."; return; }
  juce::MemoryBlock bytes; if (!file.loadFileAsData(bytes)) { importMessage = "Bestand kon niet worden gelezen."; return; }
  const auto ext = file.getFileExtension().toLowerCase();
  juce::String format = "Onbekend formaat", status = "bronbestand bewaard";
  juce::String presetName = file.getFileNameWithoutExtension();
  juce::StringArray notes; juce::StringPairArray fields; int parsed = 0, applied = 0;
  const auto* p = static_cast<const juce::uint8*>(bytes.getData()); const auto n = bytes.getSize();
  auto setActual = [this](const juce::String& id, float v) { if (auto* q = state.getParameter(id)) q->setValueNotifyingHost(q->convertTo0to1(v)); };
  auto key = [](juce::String x) { return x.toLowerCase().removeCharacters(" _-./\\:"); };
  if (ext == ".h2p") {
   format = "u-he H2P (Diva e.a.)";
   auto txt = juce::String::fromUTF8(static_cast<const char*>(bytes.getData()), (int)n);
   for (auto line : juce::StringArray::fromLines(txt)) {
    line = line.trim(); if (line.isEmpty() || line.startsWithChar('#') || line.startsWithChar(';')) continue;
    int eq = line.indexOfChar('='); if (eq <= 0) continue;
    auto k0 = line.substring(0,eq).trim(), v0 = line.substring(eq+1).trim();
    if (k0.isEmpty() || v0.isEmpty() || k0.length()>128 || v0.length()>256) continue;
    fields.set(k0,v0); ++parsed; auto k = key(k0); float v = v0.getFloatValue();
    if (k == "name" || k == "presetname") continue;
    if (k.contains("cutoff") || k == "vcfcutoff" || k == "filterfreq") { setActual("C", v >= 0 && v <= 100 ? 100.0f + (v/100.0f)*17900.0f : juce::jlimit(100.0f,18000.0f,v)); ++applied; }
    else if (k.contains("attack") && (k.contains("amp") || k == "attack" || k.contains("env"))) { setActual("A", v >= 0 && v <= 100 ? 0.001f + (v/100.0f)*(v/100.0f)*1.999f : juce::jlimit(0.001f,2.0f,v)); ++applied; }
    else if (k.contains("decay") && (k.contains("amp") || k == "decay" || k.contains("env"))) { setActual("DEC", v >= 0 && v <= 100 ? 0.01f + (v/100.0f)*3.99f : juce::jlimit(0.01f,4.0f,v)); ++applied; }
    else if (k.contains("sustain") && (k.contains("amp") || k == "sustain" || k.contains("env"))) { setActual("SUS", v >= 0 && v <= 100 ? v/100.0f : juce::jlimit(0.0f,1.0f,v)); ++applied; }
    else if (k.contains("release") && (k.contains("amp") || k == "release" || k.contains("env"))) { setActual("R", v >= 0 && v <= 100 ? 0.03f + (v/100.0f)*(v/100.0f)*4.97f : juce::jlimit(0.03f,5.0f,v)); ++applied; }
    else if (k == "volume" || k == "mastervolume" || k == "masterlevel" || k == "mainvolume" || k == "mastervol") { setActual("V",juce::jlimit(0.05f,1.0f,v)); ++applied; }
    else if (k.contains("detune") || k == "unison") { setActual("D",v >= 0 && v <= 100 ? v*0.3f : juce::jlimit(0.0f,30.0f,v)); ++applied; }
   }
   status = parsed ? "tekstvelden uitgelezen" : "geen leesbare key/value-velden";
   notes.add("Alle bronvelden blijven bewaard. Alleen herkenbare parameters zijn naar de beperkte doelknoppen vertaald; oscillator-, modulatie- en effectstructuren zijn nog niet volledig omgezet.");
  } else if (ext == ".fxp" || ext == ".fxb") {
   format = "VST2 FXP/FXB (Serum 1 / Sylenth1 e.a.)";
   if (n >= 60 && std::memcmp(p,"CcnK",4)==0) {
    auto kind=juce::String::fromUTF8(reinterpret_cast<const char*>(p+8),4);
    auto pluginId=juce::String::fromUTF8(reinterpret_cast<const char*>(p+16),4);
    auto headerName=juce::String::fromUTF8(reinterpret_cast<const char*>(p+28),28).trim(); if(headerName.isNotEmpty())presetName=headerName;
    const auto chunkLength=(juce::uint32(p[56])<<24)|(juce::uint32(p[57])<<16)|(juce::uint32(p[58])<<8)|juce::uint32(p[59]);
    if(kind=="FPCh" && pluginId=="XfsX" && chunkLength>0 && chunkLength<=n-60) {
     juce::MemoryInputStream compressed(p+60,chunkLength,false);
     juce::GZIPDecompressorInputStream decoder(&compressed,false,juce::GZIPDecompressorInputStream::zlibFormat);
     juce::MemoryBlock raw; decoder.readIntoMemoryBlock(raw,8*1024*1024);
     if(raw.getSize()>0x3460+299*4) {
      const auto* q=static_cast<const juce::uint8*>(raw.getData());
      auto getF=[&](size_t o){juce::uint32 bits=juce::uint32(q[o])|(juce::uint32(q[o+1])<<8)|(juce::uint32(q[o+2])<<16)|(juce::uint32(q[o+3])<<24);float v=0;std::memcpy(&v,&bits,4);return v;};
      for(int i=0;i<299;++i){float v=getF(0x3460+size_t(i)*4);if(std::isfinite(v))fields.set("serum1.param."+juce::String(i),juce::String(v,8));}
      const int ids[]={0,1,7,35,36,37,38,39,45,46};const char* names[]={"mastervol","a_vol","a_unidet","env1_atk_ms","env1_hold_ms","env1_dec_s","env1_sus_db","env1_rel_ms","fil_cutoff","fil_reso"};
      for(int i=0;i<10;++i){float v=getF(0x3460+size_t(ids[i])*4);if(std::isfinite(v))fields.set(juce::String("serum1.")+names[i],juce::String(v,8));}
      float master=getF(0x3460), detune=getF(0x3460+7*4), atk=getF(0x3460+35*4), decay=getF(0x3460+37*4), susDb=getF(0x3460+38*4), rel=getF(0x3460+39*4), cut=getF(0x3460+45*4);
      if(std::isfinite(master)){setActual("V",juce::jlimit(0.05f,1.0f,master));++applied;}
      if(std::isfinite(detune)){setActual("D",juce::jlimit(0.0f,30.0f,detune*30.0f));++applied;}
      if(std::isfinite(atk)){setActual("A",juce::jlimit(0.001f,2.0f,atk/1000.0f));++applied;}
      if(std::isfinite(decay)){setActual("DEC",juce::jlimit(0.01f,4.0f,decay));++applied;}
      if(std::isfinite(susDb)){const float sus=susDb>=0.0f&&susDb<=1.0f?susDb:std::pow(10.0f,susDb/20.0f);setActual("SUS",juce::jlimit(0.0f,1.0f,sus));++applied;}
      if(std::isfinite(rel)){setActual("R",juce::jlimit(0.03f,5.0f,rel/1000.0f));++applied;}
      if(std::isfinite(cut)){setActual("C",cut>=0&&cut<=1?100.0f+cut*17900.0f:juce::jlimit(100.0f,18000.0f,cut));++applied;}
      parsed=299;status="Serum 1 zlib-klankdata en 299 synthparameters uitgelezen";
     } else notes.add("Serum 1 chunk is uitgepakt, maar de verwachte parameterzone ontbreekt.");
    } else if(kind=="FPCh" && pluginId=="syl1" && chunkLength>0 && chunkLength<=n-60) {
     const auto* q=p+60;
     if(chunkLength>=20+990 && std::memcmp(q,"1lys",4)==0) {
      auto getF=[&](size_t o){juce::uint32 bits=juce::uint32(q[o])|(juce::uint32(q[o+1])<<8)|(juce::uint32(q[o+2])<<16)|(juce::uint32(q[o+3])<<24);float v=0;std::memcpy(&v,&bits,4);return v;};
      const size_t base=20;
      const float attack=getF(base+20), decay=getF(base+24), release=getF(base+28), sustain=getF(base+32), cutoff=getF(base+188), volume=getF(base+292), detune=getF(base+344);
      const char* names[]={"ampEnvAAttack","ampEnvADecay","ampEnvARelease","ampEnvASustain","filterACutoff","mainVolume","oscA1Detune"};
      const float vals[]={attack,decay,release,sustain,cutoff,volume,detune};
      for(int i=0;i<7;++i)if(std::isfinite(vals[i]))fields.set(juce::String("sylenth1.")+names[i],juce::String(vals[i],8));
      for(size_t off=0;off<988;off+=4){float v=getF(base+off);if(std::isfinite(v))fields.set("sylenth1.raw."+juce::String((int)off),juce::String(v,8));}
      if(std::isfinite(volume)){setActual("V",juce::jlimit(0.05f,1.0f,volume/10.0f));++applied;}
      if(std::isfinite(attack)){setActual("A",juce::jlimit(0.001f,2.0f,attack/5.0f));++applied;}
      if(std::isfinite(decay)){setActual("DEC",juce::jlimit(0.01f,4.0f,decay/2.5f));++applied;}
      if(std::isfinite(sustain)){setActual("SUS",juce::jlimit(0.0f,1.0f,sustain/10.0f));++applied;}
      if(std::isfinite(release)){setActual("R",juce::jlimit(0.03f,5.0f,release/2.0f));++applied;}
      if(std::isfinite(cutoff)){setActual("C",juce::jlimit(100.0f,18000.0f,cutoff));++applied;}
      if(std::isfinite(detune)){setActual("D",juce::jlimit(0.0f,30.0f,detune*3.0f));++applied;}
      parsed=7;status="Sylenth1 FXP-envelope-, filter- en oscillatorparameters uitgelezen";
     } else notes.add("Sylenth1 FXP-header herkend, maar de inhoudsversie of lengte wijkt af; bron is bewaard.");
    } else if(kind=="FPCh" && pluginId=="NEXU" && chunkLength>0 && chunkLength<=n-60) {
     const auto* q=p+60;
     fields.set("nexus.fxp.pluginId",pluginId);
     fields.set("nexus.fxp.pluginVersion",juce::String((juce::uint32(p[20])<<24)|(juce::uint32(p[21])<<16)|(juce::uint32(p[22])<<8)|juce::uint32(p[23])));
     fields.set("nexus.fxp.chunkSize",juce::String(chunkLength));
     fields.set("nexus.fxp.chunkSignature",juce::String::toHexString(q,(int)juce::jmin<juce::uint32>(chunkLength,32)));
     juce::String readable; int strings=0;
     for(juce::uint32 pos=0;pos<chunkLength;){
      while(pos<chunkLength&&(q[pos]<32||q[pos]>126))++pos;
      const auto begin=pos;
      while(pos<chunkLength&&q[pos]>=32&&q[pos]<=126)++pos;
      const auto count=pos-begin;
      if(count>=4&&count<=128&&strings<256){
       auto value=juce::String::fromUTF8((const char*)q+begin,(int)count).trim();
       if(value.isNotEmpty()){fields.set("nexus.fxp.text."+juce::String(strings++),value);if(readable.isNotEmpty())readable+=" | ";readable+=value;}
      }
     }
     fields.set("nexus.fxp.readableStringCount",juce::String(strings));
     if(readable.isNotEmpty())fields.set("nexus.fxp.readableTextPreview",readable.substring(0,2048));
     parsed=strings;
     status="Nexus VST2-presetcontainer herkend; binaire inhoud en leesbare metadata geïndexeerd";
     notes.add("Nexus gebruikt een eigen binaire presetinhoud. De originele presetbytes blijven behouden; alleen expliciet leesbare tekst is uitgelezen. Er worden geen willekeurige binaire waarden als synthknoppen geïnterpreteerd.");
    } else if(kind=="FxCk") {
     const auto count=(juce::uint32(p[24])<<24)|(juce::uint32(p[25])<<16)|(juce::uint32(p[26])<<8)|juce::uint32(p[27]);
     if(count<=4096 && 56u+size_t(count)*4u<=n) {
      for(juce::uint32 i=0;i<count;++i){const auto off=56+i*4;const juce::uint32 bits=(juce::uint32(p[off])<<24)|(juce::uint32(p[off+1])<<16)|(juce::uint32(p[off+2])<<8)|juce::uint32(p[off+3]);float f=0;std::memcpy(&f,&bits,4);if(std::isfinite(f))fields.set("vst2.parameter."+juce::String(i),juce::String(f,8));}
      parsed=(int)count;status="generieke VST2-parameters uitgelezen";
     }
    } else notes.add("Dit FXP/FXB-bestand is geen ondersteunde Serum 1- of Sylenth1-preset. De volledige bron blijft bewaard.");
   } else notes.add("Geen geldige CcnK-header gevonden. De bronbytes zijn wel in de projectsessie bewaard.");
   if(applied>0)notes.add("De herkende basisparameters zijn naar de eigen synth vertaald; complexe oscillator-, modulatie- en effectstructuren zijn niet één-op-één overgenomen.");
   else notes.add("Voor dit vendor-formaat is nog geen gevalideerde parameterdecoder beschikbaar; brondata blijft behouden.");
  } else if (ext == ".serumpreset") {
   format="Serum 2";
   if(n>=25&&std::memcmp(p,"XferJson\0",9)==0){
    const juce::uint32 jsonLen=juce::uint32(p[9])|(juce::uint32(p[10])<<8)|(juce::uint32(p[11])<<16)|(juce::uint32(p[12])<<24);
    const size_t jsonOffset=17;
    if(jsonLen>0&&jsonLen<=1024*1024&&jsonLen<=n-jsonOffset&&n-jsonOffset-(size_t)jsonLen>=8){
     auto meta=juce::JSON::parse(juce::String::fromUTF8((const char*)p+jsonOffset,(int)jsonLen));
     if(auto*o=meta.getDynamicObject()){auto nm=o->getProperty("presetName").toString();if(nm.isEmpty())nm=o->getProperty("name").toString();if(nm.isNotEmpty())presetName=nm;}
     const size_t headerOffset=jsonOffset+(size_t)jsonLen;
     const juce::uint32 compressedLen=juce::uint32(p[headerOffset])|(juce::uint32(p[headerOffset+1])<<8)|(juce::uint32(p[headerOffset+2])<<16)|(juce::uint32(p[headerOffset+3])<<24);
     const juce::uint32 version=juce::uint32(p[headerOffset+4])|(juce::uint32(p[headerOffset+5])<<8)|(juce::uint32(p[headerOffset+6])<<16)|(juce::uint32(p[headerOffset+7])<<24);
     const size_t payloadOffset=headerOffset+8;
     const size_t payloadAvailable=n-payloadOffset;
     if(version==2&&compressedLen>0&&compressedLen<=payloadAvailable){
      const size_t payloadLen=(size_t)compressedLen;
      const unsigned long long frameSize=ZSTD_getFrameContentSize(p+payloadOffset,payloadLen);
      if(frameSize!=ZSTD_CONTENTSIZE_ERROR){
       const size_t capacity=frameSize==ZSTD_CONTENTSIZE_UNKNOWN?32u*1024u*1024u:(size_t)frameSize;
       if(capacity>0&&capacity<=32u*1024u*1024u){
        juce::MemoryBlock raw(capacity);
        const size_t got=ZSTD_decompress(raw.getData(),capacity,p+payloadOffset,payloadLen);
        if(!ZSTD_isError(got)&&got>0&&got<=capacity){
         presetdecode::Reader reader(raw.getData(),got);auto root=reader.get();
         std::function<void(const juce::var&,juce::String)> walk;
         walk=[&](const juce::var&v,juce::String module){
          if(auto*o=v.getDynamicObject())for(auto&pr:o->getProperties()){auto k=pr.name.toString(),nk=key(k);auto val=pr.value;if(val.isObject()||val.isArray()){walk(val,k=="plainParams"?module:k);continue;}double d=presetdecode::num(val);if(!std::isfinite(d))continue;fields.set("serum2."+module+"."+k,val.toString());++parsed;auto m=module.toLowerCase();
           if(m.startsWith("env0")&&nk.contains("attack")){float x=(float)(0.001+std::pow(juce::jlimit(0.0,1.0,d),2.2)*1.999);setActual("A",juce::jlimit(0.001f,2.0f,x));++applied;}
           else if(m.startsWith("env0")&&nk.contains("decay")){float x=(float)(0.01+std::pow(juce::jlimit(0.0,1.0,d),1.8)*3.99);setActual("DEC",juce::jlimit(0.01f,4.0f,x));++applied;}
           else if(m.startsWith("env0")&&nk.contains("sustain")){setActual("SUS",juce::jlimit(0.0f,1.0f,(float)d));++applied;}
           else if(m.startsWith("env0")&&nk.contains("release")){float x=(float)(0.03+std::pow(juce::jlimit(0.0,1.0,d),2)*4.97);setActual("R",juce::jlimit(0.03f,5.0f,x));++applied;}
           else if((m.startsWith("voicefilter0")||m.startsWith("filter0"))&&nk.contains("cutoff")){float x=(float)(100+juce::jlimit(0.0,1.0,d)*17900);setActual("C",juce::jlimit(100.0f,18000.0f,x));++applied;}
           else if(m.startsWith("oscillator0")&&nk.contains("detune")){setActual("D",juce::jlimit(0.0f,30.0f,(float)(d*30)));++applied;}
          }else if(auto*ar=v.getArray())for(auto&x:*ar)walk(x,module);
         };
         walk(root,"root");status="Serum 2 CBOR/Zstandard-klankdata gedecodeerd";notes.add("Moduleparameters uitgelezen; herkenbare basisinstellingen vertaald. Wavetables, samples, FX-routes en volledige modulatiematrix worden niet identiek gereproduceerd.");
        }else notes.add("Serum 2 Zstandard-payload kon niet worden gedecomprimeerd binnen de 32 MB veiligheidslimiet.");
       }else notes.add("Serum 2-uitgepakte klankdata is groter dan de 32 MB veiligheidslimiet.");
      }else notes.add("Serum 2 Zstandard-payload heeft geen geldige frame-header.");
     }else notes.add("Serum 2-versie of gecomprimeerde payloadlengte wordt niet ondersteund.");
    }else notes.add("Serum 2 JSON-header is ongeldig of onvolledig.");
   }else notes.add("Geen geldige Serum 2 XferJson-header gevonden.");
   if(applied==0)status="Serum 2-bestand herkend; metadata/bron bewaard, geen basisparameter gemapt.";
  } else if (ext == ".syx") {
   format="Access Virus C SysEx";
   bool found=false;
   for(size_t i=0;i+266<=n && !found;++i) {
    if(p[i]!=0xF0||p[i+1]!=0x00||p[i+2]!=0x20||p[i+3]!=0x33||p[i+4]!=0x01||p[i+6]!=0x10)continue;
    bool hasChecksum=false;
    if(i+266<n && p[i+266]==0xF7) hasChecksum=true;
    else if(i+265<n && p[i+265]==0xF7) hasChecksum=false;
    else continue;
    if(hasChecksum){unsigned sum=0;for(size_t k=i+5;k<i+265;++k)sum+=p[k];if((sum&0x7F)!=p[i+265]){notes.add("Virus C SysEx-checksum klopt niet; patch niet toegepast.");continue;}}
    const auto* d=p+i+9;
    for(int k=0;k<256;++k)fields.set(juce::String(k<128?"virus.pageA.":"virus.pageB.")+juce::String(k%128),juce::String(d[k]));
    juce::String nm;for(int k=0;k<10;++k){const auto ch=d[240+k];if(ch>=32&&ch<127)nm+=(juce::juce_wchar)ch;}if(nm.trim().isNotEmpty())presetName=nm.trim();
    const float cutoff=d[40]/127.0f, attack=d[59]/127.0f, decay=d[60]/127.0f, sustain=d[61]/127.0f, release=d[63]/127.0f, volume=d[91]/127.0f, detune=d[98]/127.0f;
    setActual("C",100.0f+cutoff*17900.0f);setActual("A",0.001f+attack*attack*1.999f);setActual("DEC",0.01f+decay*decay*3.99f);setActual("SUS",sustain);setActual("R",0.03f+release*release*4.97f);setActual("V",juce::jlimit(0.05f,1.0f,volume));setActual("D",detune*30.0f);
    applied=7;parsed=256;status="Virus C single-dump parameters en patchnaam uitgelezen";found=true;
   }
   if(!found)notes.add("Geen geldige Virus C single-program SysEx-dump gevonden. De bytes blijven bewaard.");
   else notes.add("256 Virus C single parameters zijn bewaard. Cutoff, amp attack/release, patchvolume en unison-detune zijn naar de eigen synth vertaald; envelope-tijdschaling en filtercurve zijn benaderingen.");
  } else if (ext == ".mid" || ext == ".midi") { format="MIDI-bestand"; notes.add("MIDI-bestand byte voor byte bewaard; embedded SysEx events worden nog niet uitgepakt."); }
  else if (ext == ".spf" || ext == ".spf2" || ext == ".sbf" || ext == ".swzip" || ext == ".nxs" || ext == ".nxp" || ext == ".nksf" || ext == ".nxe" || ext == ".nxp_config") {
   const bool isSpire=ext==".spf"||ext==".spf2"||ext==".sbf"||ext==".swzip";
   format=isSpire?"Reveal Sound Spire":"reFX Nexus / NKS";
   auto applyJson=[&](const void* data,size_t len,const juce::String& prefix,bool applyToEngine)->bool{
    if(len==0||len>8*1024*1024)return false;
    auto txt=juce::String::fromUTF8((const char*)data,(int)len);
    auto applyOne=[&](const juce::String& k0,const juce::var& val){
     const auto k=key(k0);if(!val.isDouble()&&!val.isInt()&&!val.isInt64()&&!val.isString())return;
     const float v=val.toString().getFloatValue();if(!std::isfinite(v))return;
     fields.set(prefix+k0,val.toString());++parsed;if(!applyToEngine)return;
     if(k=="env1att"||k=="ampattack"||k=="attack"){setActual("A",juce::jlimit(0.001f,2.0f,v));++applied;}
     else if(k=="env1dec"||k=="ampdecay"||k=="decay"){setActual("DEC",juce::jlimit(0.01f,4.0f,v));++applied;}
     else if(k=="env1sus"||k=="ampsustain"||k=="sustain"){setActual("SUS",juce::jlimit(0.0f,1.0f,v));++applied;}
     else if(k=="env1rel"||k=="amprelease"||k=="release"){setActual("R",juce::jlimit(0.03f,5.0f,v));++applied;}
     else if(k=="flt1cut"||k=="filtercutoff"||k=="cutoff"){setActual("C",v>=0.0f&&v<=1.0f?100.0f+v*17900.0f:juce::jlimit(100.0f,18000.0f,v));++applied;}
     else if(k=="volume"||k=="mastervolume"||k=="mastervol"){setActual("V",juce::jlimit(0.05f,1.0f,v));++applied;}
     else if(k=="osc1udet"){setActual("D",juce::jlimit(0.0f,30.0f,std::abs(v-0.5f)*60.0f));++applied;}
     else if(k=="mixosc1"){setActual("MIX1",juce::jlimit(0.0f,1.0f,v));++applied;}
     else if(k=="mixosc2"){setActual("MIX2",juce::jlimit(0.0f,1.0f,v));++applied;}
     else if(k=="mixosc3"){setActual("MIX3",juce::jlimit(0.0f,1.0f,v));++applied;}
     else if(k=="mixosc4"){setActual("MIX4",juce::jlimit(0.0f,1.0f,v));++applied;}
     else if(k=="revwet"){setActual("REV",juce::jlimit(0.0f,1.0f,v));++applied;}
     else if(k=="arpon"){setActual("ARPON",v>0.5f?1.0f:0.0f);++applied;}
     else if(k=="arpspeed"){const int div=juce::jlimit(1,64,(int)std::round(v*999.0f));setActual("ARPDIV",div);++applied;}
     else if(k=="arplength"){setActual("ARPLEN",juce::jlimit(1.0f,16.0f,std::round(v*16.0f)));++applied;}
     else if(k.startsWith("arpnote")){const int step=k.substring(7).getIntValue();if(step>=1&&step<=16){setActual("ARPSTEP"+juce::String(step),juce::jlimit(-24.0f,24.0f,(v-0.5f)*24.0f));++applied;}}
     else if(k.startsWith("arpvel")){const int step=k.substring(6).getIntValue();if(step>=1&&step<=16){setActual("ARPV"+juce::String(step),juce::jlimit(0.0f,1.0f,v));++applied;}}
     else if(k=="delwet"){setActual("DEL",juce::jlimit(0.0f,1.0f,v));++applied;}
     else if(k=="deltimel"){setActual("DELTIME",juce::jlimit(0.05f,1.5f,0.05f+v*1.45f));++applied;}
     else if(k=="flt1res"){setActual("RES",juce::jlimit(0.0f,1.0f,v));++applied;}
     else if(k=="osc1oct"||k=="osc1note"||k=="osc1fine"||k=="osc2oct"||k=="osc2note"||k=="osc2fine"||k=="osc3oct"||k=="osc3note"||k=="osc3fine"||k=="osc4oct"||k=="osc4note"||k=="osc4fine"){
      const int osc=k.startsWith("osc1")?1:k.startsWith("osc2")?2:k.startsWith("osc3")?3:4;
      const float scale=k.endsWith("oct")?48.0f:k.endsWith("note")?12.0f:2.0f;
      const float shift=(v-0.5f)*scale;const auto id="TUNE"+juce::String(osc);
      auto* q=state.getParameter(id);if(q){const float current=q->convertFrom0to1(q->getValue());setActual(id,current+shift);}++applied;
     }
     else if(k=="osc1pan"||k=="osc2pan"||k=="osc3pan"||k=="osc4pan"){
      const int osc=k[3]-'0';setActual("PAN"+juce::String(osc),juce::jlimit(-1.0f,1.0f,(v-0.5f)*2.0f));++applied;
     }
    };
    auto root=juce::JSON::parse(txt);auto* ro=root.getDynamicObject();
    if(!ro){
     auto xml=juce::XmlDocument::parse(txt);
     if(!xml)return false;
     std::function<void(const juce::XmlElement&)> walkXml;
     walkXml=[&](const juce::XmlElement& el){
      const auto paramName=el.getStringAttribute("name");const auto paramValue=el.getStringAttribute("value");
      if(paramName.isNotEmpty()&&paramValue.isNotEmpty())applyOne(paramName,juce::var(paramValue));
      for(int ai=0;ai<el.getNumAttributes();++ai)applyOne(el.getAttributeName(ai),juce::var(el.getAttributeValue(ai)));
      for(auto* child=el.getFirstChildElement();child;child=child->getNextElement())walkXml(*child);
     };
     walkXml(*xml);return parsed>0;
    }
    auto pars=ro->getProperty("parameters");auto* po=pars.getDynamicObject();if(!po)po=ro;
    auto nm=ro->getProperty("name").toString();if(nm.isEmpty())nm=ro->getProperty("presetName").toString();if(applyToEngine&&nm.isNotEmpty())presetName=nm;
    auto author=ro->getProperty("author").toString();if(author.isNotEmpty())fields.set(prefix+"author",author);
    for(auto& pr:po->getProperties())applyOne(pr.name.toString(),pr.value);
    return true;
   };
   bool decoded=false;
   if(ext==".swzip"||ext==".sbf"||ext==".nxe"){
    if(n>=4&&p[0]=='P'&&p[1]=='K'){
     juce::ZipFile archive(file);int entries=archive.getNumEntries();int presetEntries=0;bool selectedPreset=false;
     for(int z=0;z<entries;++z)if(auto*entry=archive.getEntry(z)){
      const auto name=entry->filename;fields.set((isSpire?"spire.archive.":"nexus.archive.")+juce::String(z),name);
      const auto lower=name.toLowerCase();
      const bool presetFile=lower.endsWith(".spf2")||lower.endsWith(".spf")||lower.endsWith(".nxp")||lower.endsWith(".nxs")||lower.endsWith(".nxp_config")||lower.endsWith(".json")||lower.endsWith(".xml")||lower.endsWith(".nxp_config");
      if(!presetFile||lower.contains("manifest")||lower.contains("metadata"))continue;
      std::unique_ptr<juce::InputStream> stream(archive.createStreamForEntry(z));
      if(!stream)continue;juce::MemoryBlock item;stream->readIntoMemoryBlock(item,8*1024*1024);
      if(applyJson(item.getData(),item.getSize(),(isSpire?"spire.":"nexus.")+name+".",!selectedPreset)){++presetEntries;decoded=true;selectedPreset=true;}
     }
     status=juce::String(isSpire?"Spire-bank uitgepakt; ":"Nexus-expansion uitgepakt; ")+juce::String(entries)+" bestanden, "+juce::String(presetEntries)+" presetbestanden als JSON verwerkt";
     if(!decoded)notes.add("Archief is geopend en geïnventariseerd, maar bevatte geen herkenbare JSON-presets. Binaire interne presetrecords zijn nog niet gedecodeerd.");
    }else notes.add("Dit bank-/expansionbestand heeft geen herkenbare ZIP-container.");
   }else if(ext==".spf"||ext==".spf2"||ext==".nxp"||ext==".nxs"||ext==".nksf"||ext==".nxp_config"){
    decoded=applyJson(bytes.getData(),bytes.getSize(),isSpire?"spire.":"nexus.",true);
    if(!decoded){
     auto txt=juce::String::fromUTF8((const char*)p,(int)n);
     for(auto line:juce::StringArray::fromLines(txt)){line=line.trim();int eq=line.indexOfChar('=');if(eq<=0||eq>128)continue;auto k0=line.substring(0,eq).trim(),v0=line.substring(eq+1).trim();if(v0.isEmpty()||v0.length()>128)continue;fields.set((isSpire?"spire.":"nexus.")+k0,v0);++parsed;float v=v0.getFloatValue();auto k=key(k0);
      if(k.contains("cutoff")){setActual("C",v>=0&&v<=1?100.0f+v*17900.0f:juce::jlimit(100.0f,18000.0f,v));++applied;}
      else if(k.contains("attack")){setActual("A",juce::jlimit(0.001f,2.0f,v));++applied;}
      else if(k.contains("decay")){setActual("DEC",juce::jlimit(0.01f,4.0f,v));++applied;}
      else if(k.contains("sustain")){setActual("SUS",juce::jlimit(0.0f,1.0f,v));++applied;}
      else if(k.contains("release")){setActual("R",juce::jlimit(0.03f,5.0f,v));++applied;}
      else if(k.contains("volume")){setActual("V",juce::jlimit(0.05f,1.0f,v));++applied;}
     }
     decoded=parsed>0;
    }
    status=decoded?(isSpire?"Spire JSON-presetparameters uitgelezen":"Nexus presettekst/JSON uitgelezen"):(isSpire?"Spire-bestand herkend maar geen leesbare JSON-parameters gevonden":"Nexus-bestand herkend maar geen leesbare presetparameters gevonden");
   }
   if(decoded)notes.add("De volledige gevonden parameterlijst is in de projectsessie bewaard. Oscillator-mixen, amp-envelope, filter, unison-detune en reverb zijn naar de eigen synth-engine vertaald; proprietary wavetables, samplelagen en alle vendor-FX/modulaties zijn niet identiek.");
   else notes.add(isSpire?"Spire-bronbestand is bewaard; verdere decoderondersteuning is nodig voor deze variant.":"Nexus-bronbestand is bewaard. Sampleafhankelijke presets vereisen ook de bijbehorende samples; deze worden niet uit een presetbestand alleen gereconstrueerd.");
  }
  else notes.add("Onbekend presetformaat; originele bytes zijn bewaard.");
  importedPreset = juce::ValueTree("ImportedPreset");
  importedPreset.setProperty("sourceFormat",format,nullptr); importedPreset.setProperty("sourceFileName",file.getFileName(),nullptr); importedPreset.setProperty("sourcePresetName",presetName,nullptr);
  importedPreset.setProperty("importStatus",status,nullptr); importedPreset.setProperty("originalBytesBase64",bytes.toBase64Encoding(),nullptr);
  juce::ValueTree parsedTree("ParsedParameters");
  for(int i=0;i<fields.size();++i){juce::ValueTree v("Parameter");v.setProperty("name",fields.getAllKeys()[i],nullptr);v.setProperty("value",fields.getAllValues()[i],nullptr);parsedTree.addChild(v,-1,nullptr);}
  importedPreset.addChild(parsedTree,-1,nullptr);
  importMessage=file.getFileName()+" | "+format+" | "+status+" | velden: "+juce::String(parsed)+" | toegepast: "+juce::String(applied);
  for(auto& note:notes) importMessage+="\n"+note;
 }
 juce::String getImportMessage() const { return importMessage; }

 void getStateInformation(juce::MemoryBlock& d)override{auto tree=state.copyState();tree.addChild(importedPreset.createCopy(),-1,nullptr);if(auto x=tree.createXml())copyXmlToBinary(*x,d);}
 void setStateInformation(const void* d,int n)override{if(auto x=getXmlFromBinary(d,n)){auto tree=juce::ValueTree::fromXml(*x);auto imported=tree.getChildWithName("ImportedPreset");if(imported.isValid())importedPreset=imported.createCopy();tree.removeChild(imported,nullptr);state.replaceState(tree);}}
 juce::ValueTree importedPreset{"ImportedPreset"}; juce::String importMessage{"Nog geen preset geïmporteerd."};
 std::atomic<float> outputLevel{0.0f};
 juce::Synthesiser synth; juce::Reverb reverb; juce::AudioBuffer<float> delayBuffer; int delayWritePosition=0;
 juce::Array<int> heldNotes;juce::Array<float> heldVelocities;int arpCurrentNote=-1,arpSamplesRemaining=0,arpIndex=0;
};
class UniversalEditor final:public juce::AudioProcessorEditor, private juce::Timer{
public:
 explicit UniversalEditor(UniversalProcessor& p):AudioProcessorEditor(p),proc(p){
  setSize(760,540);
  title.setText("THE ONE",juce::dontSendNotification);title.setColour(juce::Label::textColourId,accent);title.setFont(juce::Font(25.0f,juce::Font::bold));addAndMakeVisible(title);
  subtitle.setText("ONE SYNTH. EVERY LEAD.",juce::dontSendNotification);subtitle.setColour(juce::Label::textColourId,juce::Colour(0xff899391));subtitle.setFont(juce::Font(10.0f,juce::Font::bold));addAndMakeVisible(subtitle);
  const char* ids[]={"V","C","D","A","DEC","SUS","R"};const char* names[]={"LEVEL","FILTER","DETUNE","ATTACK","DECAY","SUSTAIN","RELEASE"};
  for(int i=0;i<7;++i){
   sliders[i].setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);sliders[i].setTextBoxStyle(juce::Slider::TextBoxBelow,false,64,18);
   sliders[i].setColour(juce::Slider::rotarySliderFillColourId,accent);sliders[i].setColour(juce::Slider::rotarySliderOutlineColourId,juce::Colour(0xff343a3d));sliders[i].setColour(juce::Slider::thumbColourId,juce::Colour(0xfff0f2ed));sliders[i].setColour(juce::Slider::textBoxTextColourId,juce::Colour(0xffe6e9e3));sliders[i].setColour(juce::Slider::textBoxBackgroundColourId,juce::Colour(0xff202629));sliders[i].setColour(juce::Slider::textBoxOutlineColourId,juce::Colour(0xff343a3d));
   addAndMakeVisible(sliders[i]);labels[i].setText(names[i],juce::dontSendNotification);labels[i].setJustificationType(juce::Justification::centred);labels[i].setColour(juce::Label::textColourId,juce::Colour(0xffaeb6b4));labels[i].setFont(juce::Font(10.0f,juce::Font::bold));addAndMakeVisible(labels[i]);attach[i]=std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.state,ids[i],sliders[i]);
  }
  const char* styles[]={"EMOTIONAL","AGGRESSIVE","FULL"};for(int i=0;i<3;++i){buttons[i].setButtonText(styles[i]);buttons[i].setColour(juce::TextButton::buttonColourId,juce::Colour(0xff242b2d));buttons[i].setColour(juce::TextButton::textColourOffId,juce::Colour(0xffe6e9e3));addAndMakeVisible(buttons[i]);buttons[i].onClick=[this,i]{style(i);};}
  generate.setButtonText("SURPRISE ME");generate.setColour(juce::TextButton::buttonColourId,accent);generate.setColour(juce::TextButton::textColourOffId,juce::Colour(0xff111719));addAndMakeVisible(generate);
  generate.onClick=[this]{auto r=juce::Random();set("V",r.nextFloat()*0.5f+0.4f);set("C",r.nextFloat()*14000+1500);set("D",r.nextFloat()*24);set("A",r.nextFloat()*0.25f);set("DEC",r.nextFloat()*2.5f+0.1f);set("SUS",r.nextFloat()*0.6f+0.35f);set("R",r.nextFloat()*2+0.2f);style(r.nextInt(3));};
  import.setButtonText("IMPORT PRESET");import.setColour(juce::TextButton::buttonColourId,juce::Colour(0xff242b2d));import.setColour(juce::TextButton::textColourOffId,accent);addAndMakeVisible(import);import.onClick=[this]{choosePreset();};
  status.setText(proc.getImportMessage(),juce::dontSendNotification);status.setColour(juce::Label::textColourId,juce::Colour(0xff929b98));status.setFont(juce::Font(10.0f));addAndMakeVisible(status);startTimerHz(30);
 }
 void set(const char* id,float v){if(auto* q=proc.state.getParameter(id))q->setValueNotifyingHost(q->convertTo0to1(v));}
 void style(int i){set("M",float(i)*0.5f);if(i==0){set("A",0.18f);set("DEC",1.6f);set("SUS",0.82f);set("R",3.8f);set("D",18);set("C",6500);set("PITCHDROP",12);set("VIBRATE",0.32f);set("MIX1",0.34f);set("MIX2",0.30f);set("MIX3",0.22f);set("MIX4",0.14f);}else if(i==1){set("A",0.001f);set("DEC",0.08f);set("SUS",0.35f);set("R",0.22f);set("D",4);set("C",11000);set("PITCHDROP",1.5f);set("VIBRATE",0);set("MIX1",0.50f);set("MIX2",0.25f);set("MIX3",0.15f);set("MIX4",0.10f);}else{set("A",0.015f);set("DEC",0.7f);set("SUS",0.72f);set("R",1.1f);set("D",22);set("C",14500);set("PITCHDROP",0);set("VIBRATE",0);set("MIX1",0.40f);set("MIX2",0.30f);set("MIX3",0.20f);set("MIX4",0.10f);}}
 void paint(juce::Graphics& g)override{
  g.fillAll(juce::Colour(0xff111719));g.setColour(juce::Colour(0xff1d2527));g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(8),12);g.setColour(juce::Colour(0xff343d3f));g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(8),12,1);
  g.setColour(accent);g.fillRect(20,65,720,2);drawCloudDJ(g);
  g.setColour(juce::Colour(0xff151c1e));g.fillRoundedRectangle(18,286,724,170,8);g.setColour(juce::Colour(0xff343d3f));g.drawRoundedRectangle(18,286,724,170,8,1);
  g.setColour(accent);g.setFont(juce::Font(9.0f,juce::Font::bold));g.drawText("303 CONTROL DECK",30,294,180,16,juce::Justification::left);g.setColour(juce::Colour(0xff697473));g.drawText("SOUND IN MOTION",565,294,160,16,juce::Justification::right);
 }
 void drawCloudDJ(juce::Graphics& g){
  const float level=juce::jlimit(0.0f,1.0f,proc.getOutputLevel()*3.2f);const float cutoff=proc.state.getRawParameterValue("C")->load()/18000.0f;const float drive=juce::jlimit(0.0f,1.0f,level*0.82f+cutoff*0.28f);const float bob=std::sin(float(frame)*0.10f)*2.0f;const float cx=380,cy=166+bob;
  juce::Path cloud;cloud.startNewSubPath(cx-115,cy+35);cloud.cubicTo(cx-145,cy+30,cx-138,cy-5,cx-108,cy-7);cloud.cubicTo(cx-105,cy-47,cx-55,cy-56,cx-30,cy-28);cloud.cubicTo(cx-10,cy-73,cx+53,cy-67,cx+65,cy-28);cloud.cubicTo(cx+111,cy-38,cx+135,cy+4,cx+105,cy+25);cloud.cubicTo(cx+125,cy+55,cx+83,cy+63,cx+53,cy+51);cloud.lineTo(cx-83,cy+51);cloud.closeSubPath();
  g.setColour(juce::Colour(0xff2a3436));g.fillPath(cloud);g.setColour(accent);g.strokePath(cloud,juce::PathStrokeType(2));
  const float shoulder=cy+9,angle=0.22f+drive*1.12f;auto arm=[&](float sx,float dir){float ex=sx+dir*std::sin(angle)*48,ey=shoulder-std::cos(angle)*48;g.setColour(juce::Colour(0xffe8e9df));g.drawLine(sx,shoulder,ex,ey,7);g.drawLine(ex,ey,ex+dir*5,ey-12,5);g.fillEllipse(ex-5,ey-18,10,10);};arm(cx-25,-1);arm(cx+25,1);
  g.setColour(juce::Colour(0xffe8e9df));g.fillRoundedRectangle(cx-29,cy-1,58,47,15);g.setColour(juce::Colour(0xffc7cfca));g.fillEllipse(cx-20,cy-49,40,43);g.setColour(juce::Colour(0xff111719));g.fillEllipse(cx-21,cy-51,42,19);g.drawLine(cx-10,cy-29,cx-4,cy-28,2);g.drawLine(cx+4,cy-28,cx+10,cy-29,2);g.setColour(accent);juce::Path halo;halo.addArc(cx-25,cy-43,50,45,juce::MathConstants<float>::pi*1.08f,juce::MathConstants<float>::pi*1.92f,true);g.strokePath(halo,juce::PathStrokeType(3));
  g.setColour(accent);g.setFont(juce::Font(10.0f,juce::Font::bold));g.drawText("THE SOUND GOD",cx-90,cy+63,180,16,juce::Justification::centred);g.setColour(juce::Colour(0xff7c8987));g.setFont(juce::Font(9.0f));g.drawText("HANDS UP = MORE ENERGY",cx-110,cy+79,220,14,juce::Justification::centred);
  g.setColour(juce::Colour(0xff465153));g.fillRoundedRectangle(640,cy-24,76,5,2);g.setColour(accent);g.fillRoundedRectangle(640,cy-24,76*drive,5,2);
 }
 void resized()override{title.setBounds(24,16,220,36);subtitle.setBounds(245,25,240,20);for(int i=0;i<7;++i){int x=25+i*102;labels[i].setBounds(x,315,88,18);sliders[i].setBounds(x,333,88,112);}for(int i=0;i<3;++i)buttons[i].setBounds(28+i*142,472,130,34);generate.setBounds(475,472,125,34);import.setBounds(610,472,125,34);status.setBounds(24,510,712,20);}
private:
 void timerCallback()override{++frame;repaint(0,65,getWidth(),215);}
 void choosePreset(){chooser=std::make_unique<juce::FileChooser>("Choose a synth preset",juce::File{},"*.fxp;*.fxb;*.h2p;*.syx;*.mid;*.midi;*.SerumPreset;*.spf;*.sbf;*.spf2;*.swzip;*.nksf;*.nxs;*.nxp;*.nxe;*.nxp_config");chooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,[this](const juce::FileChooser& c){auto f=c.getResult();if(f.existsAsFile()){proc.importPreset(f);status.setText(proc.getImportMessage(),juce::dontSendNotification);}});}
 static constexpr juce::uint32 accentARGB=0xffd5ff3f;const juce::Colour accent{accentARGB};UniversalProcessor& proc;juce::Label title,subtitle,status;juce::Slider sliders[7];juce::Label labels[7];std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach[7];juce::TextButton buttons[3],generate,import;std::unique_ptr<juce::FileChooser> chooser;int frame=0;
};
juce::AudioProcessorEditor* UniversalProcessor::createEditor(){return new UniversalEditor(*this);}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new UniversalProcessor();}
