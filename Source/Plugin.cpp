#include <juce_audio_utils/juce_audio_utils.h>
#include <cmath>
#include <cstring>

class SynthVoice final : public juce::SynthesiserVoice {
public:
 explicit SynthVoice(juce::AudioProcessorValueTreeState& s):state(s){}
 bool canPlaySound(juce::SynthesiserSound* s) override { return dynamic_cast<juce::SynthesiserSound*>(s)!=nullptr; }
 void startNote(int midi,float velocity,juce::SynthesiserSound*,int) override {
  phase=0; level=velocity; env.setSampleRate(getSampleRate());
  juce::ADSR::Parameters p{state.getRawParameterValue("A")->load(),0.12f,0.75f,state.getRawParameterValue("R")->load()};
  env.setParameters(p); env.noteOn();
  hz=juce::MidiMessage::getMidiNoteInHertz(midi);
 }
 void stopNote(float,bool tail) override { env.noteOff(); if(!tail){env.reset();clearCurrentNote();} }
 void pitchWheelMoved(int) override {}
 void controllerMoved(int,int) override {}
 void renderNextBlock(juce::AudioBuffer<float>& b,int start,int count) override {
  auto sr=getSampleRate(); if(sr<=0)return;
  auto det=state.getRawParameterValue("D")->load();
  auto cut=state.getRawParameterValue("C")->load();
  auto vol=state.getRawParameterValue("V")->load();
  auto mode=state.getRawParameterValue("M")->load();
  float lp=0;
  for(int i=0;i<count;++i){
   float e=env.getNextSample(); if(!env.isActive()){clearCurrentNote();break;}
   float f=hz/sr;
   auto saw=[&](double p){return float(2.0*(p-std::floor(p+0.5)));};
   float x;
   if(mode<0.5f) x=std::sin(float(juce::MathConstants<double>::twoPi*phase));
   else if(mode<1.5f) x=0.75f*saw(phase)+0.25f*std::sin(float(juce::MathConstants<double>::twoPi*phase));
   else x=(saw(phase)+saw(phase*(1.0+det*0.01))+saw(phase*(1.0-det*0.01)))/3.0f;
   phase+=f; phase-=std::floor(phase);
   float a=1.0f-std::exp(-2.0f*juce::MathConstants<float>::pi*cut/sr);
   lp+=a*(x-lp); float y=lp*e*level*vol*0.18f;
   for(int ch=0;ch<b.getNumChannels();++ch)b.addSample(ch,start+i,y);
  }
 }
private:
 juce::AudioProcessorValueTreeState& state; double phase=0,hz=440; float level=0; juce::ADSR env;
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
  p.add(std::make_unique<F>("R","Release",0.03f,5.0f,0.8f));
  p.add(std::make_unique<juce::AudioParameterChoice>("M","Mode",juce::StringArray{"Emotional","Aggressive","Full"},2));
  return p;
 }
 const juce::String getName()const override{return "Universal Synth";}
 bool acceptsMidi() const override { return true; }
 bool producesMidi() const override { return false; }
 void prepareToPlay(double sr,int)override{synth.setCurrentPlaybackSampleRate(sr);}
 void releaseResources()override{}
 bool isBusesLayoutSupported(const BusesLayout& l)const override{return l.getMainOutputChannelSet()==juce::AudioChannelSet::mono()||l.getMainOutputChannelSet()==juce::AudioChannelSet::stereo();}
 void processBlock(juce::AudioBuffer<float>& b,juce::MidiBuffer& m)override{juce::ScopedNoDenormals n;b.clear();synth.renderNextBlock(b,m,0,b.getNumSamples());}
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
    if (k.contains("cutoff") || k == "vcfcutoff" || k == "filterfreq") { setActual("C", v >= 0 && v <= 1 ? 100.0f + v*17900.0f : juce::jlimit(100.0f,18000.0f,v)); ++applied; }
    else if (k.contains("attack") && (k.contains("amp") || k == "attack" || k.contains("env"))) { setActual("A", v >= 0 && v <= 1 ? v*2.0f : juce::jlimit(0.001f,2.0f,v)); ++applied; }
    else if (k.contains("release") && (k.contains("amp") || k == "release" || k.contains("env"))) { setActual("R", v >= 0 && v <= 1 ? 0.03f+v*4.97f : juce::jlimit(0.03f,5.0f,v)); ++applied; }
    else if (k == "volume" || k == "mastervolume" || k == "masterlevel") { setActual("V",juce::jlimit(0.05f,1.0f,v)); ++applied; }
    else if (k.contains("detune") || k == "unison") { setActual("D",v >= 0 && v <= 1 ? v*30.0f : juce::jlimit(0.0f,30.0f,v)); ++applied; }
   }
   status = parsed ? "tekstvelden uitgelezen" : "geen leesbare key/value-velden";
   notes.add("Alle bronvelden blijven bewaard. Alleen herkenbare parameters zijn naar de beperkte doelknoppen vertaald; oscillator-, modulatie- en effectstructuren zijn nog niet volledig omgezet.");
  } else if (ext == ".fxp" || ext == ".fxb") {
   format = "VST2 FXP/FXB (Serum 1 / Sylenth1 e.a.)";
   if (n >= 60 && std::memcmp(p,"CcnK",4)==0) {
    auto kind = juce::String::fromUTF8(reinterpret_cast<const char*>(p+8),4);
    auto pluginId = juce::String::fromUTF8(reinterpret_cast<const char*>(p+16),4);
    if (kind == "FPCh" && pluginId == "XfsX" && n >= 64) {
     const auto chunkLength = (juce::uint32(p[56])<<24)|(juce::uint32(p[57])<<16)|(juce::uint32(p[58])<<8)|juce::uint32(p[59]);
     if (chunkLength > 0 && chunkLength <= n-60) {
      juce::MemoryInputStream compressed(p+60,chunkLength,false);
      juce::GZIPDecompressorInputStream decoder(&compressed,false,juce::GZIPDecompressorInputStream::zlibFormat);
      juce::MemoryBlock raw;
      decoder.readIntoMemoryBlock(raw,8*1024*1024);
      if (raw.getSize() > 0x3460 + 46*4) {
       const auto* q=static_cast<const juce::uint8*>(raw.getData());
       auto serumFloat=[&](size_t offset){juce::uint32 bits=juce::uint32(q[offset])|(juce::uint32(q[offset+1])<<8)|(juce::uint32(q[offset+2])<<16)|(juce::uint32(q[offset+3])<<24);float v=0;std::memcpy(&v,&bits,4);return v;};
       const int ids[]={0,1,35,36,37,38,39,45,46};
       const char* names[]={"mastervol","a_vol","env1_atk_ms","env1_hold_ms","env1_dec_s","env1_sus","env1_rel_ms","fil_cutoff","fil_reso"};
       for(int i=0;i<9;++i){float v=serumFloat(0x3460+size_t(ids[i])*4);if(std::isfinite(v))fields.set(juce::String("serum1.")+names[i],juce::String(v,8));}
       const float master=serumFloat(0x3460);
       const float attackMs=serumFloat(0x3460+35*4);
       const float releaseMs=serumFloat(0x3460+39*4);
       const float cutoff=serumFloat(0x3460+45*4);
       if(std::isfinite(master)){setActual("V",juce::jlimit(0.05f,1.0f,master));++applied;}
       if(std::isfinite(attackMs)){setActual("A",juce::jlimit(0.001f,2.0f,attackMs/1000.0f));++applied;}
       if(std::isfinite(releaseMs)){setActual("R",juce::jlimit(0.03f,5.0f,releaseMs/1000.0f));++applied;}
       if(std::isfinite(cutoff)){setActual("C",cutoff>=0.0f&&cutoff<=1.0f?100.0f+cutoff*17900.0f:juce::jlimit(100.0f,18000.0f,cutoff));++applied;}
       parsed=9;status="Serum 1 zlib-klankdata en kernparameters uitgelezen";
      } else notes.add("Serum 1 zlib-blok is uitgepakt, maar de verwachte parameterzone ontbreekt of is te kort.");
     } else notes.add("Serum 1 FXP chunklengte is ongeldig.");
    } else if (kind == "FxCk") {
     const auto count=(juce::uint32(p[24])<<24)|(juce::uint32(p[25])<<16)|(juce::uint32(p[26])<<8)|juce::uint32(p[27]);
     if(count<=4096 && 56u+size_t(count)*4u<=n) {
      for(juce::uint32 i=0;i<count;++i){const auto off=56+i*4;const juce::uint32 bits=(juce::uint32(p[off])<<24)|(juce::uint32(p[off+1])<<16)|(juce::uint32(p[off+2])<<8)|juce::uint32(p[off+3]);float f=0;std::memcpy(&f,&bits,4);if(std::isfinite(f))fields.set("vst2.parameter."+juce::String(i),juce::String(f,8));}
      parsed=(int)count;status="generieke VST2-parameters uitgelezen";
     }
    } else notes.add("Dit FXP/FXB-bestand is geen herkenbare Serum 1 of generieke parameterpreset. De volledige bron blijft bewaard.");
   } else notes.add("Geen geldige CcnK-header gevonden. De bronbytes zijn wel in de projectsessie bewaard.");
   if(format.contains("Serum 1") && applied>0) notes.add("Serum 1: mastervolume, amp-envelope attack/release en filter-cutoff zijn naar de eigen synth vertaald. Overige parameters en wavetable-inhoud blijven bewaard maar zijn nog niet volledig nagebouwd.");
   else notes.add("Sylenth1 en andere vendor-specifieke FXP-chunks zijn byte voor byte bewaard. Hun interne parameterindeling vraagt een aparte, geverifieerde decoder.");
  } else if (ext == ".serumpreset") {
   format = "Serum 2";
   if (n >= 13 && std::memcmp(p,"XferJson\0",9)==0) {
    size_t len=(size_t(p[9])|(size_t(p[10])<<8)|(size_t(p[11])<<16)|(size_t(p[12])<<24)), off=13;
    if (len>0 && len<=n-off && len<=1024*1024) { auto j=juce::JSON::parse(juce::String::fromUTF8(reinterpret_cast<const char*>(p+off),(int)len)); if(auto* o=j.getDynamicObject()){parsed=o->getProperties().size();status="Serum 2 metadata uitgelezen";} }
   }
   notes.add("De gecomprimeerde Serum-engine-state, wavetables en modulatiematrix zijn nog niet naar de eigen synth-engine vertaald.");
  } else if (ext == ".syx" || ext == ".mid" || ext == ".midi") { format="Virus C / MIDI SysEx"; notes.add("De volledige MIDI/SysEx-data is bewaard. De Virus C decoder moet model, command, checksum en parameterindeling nog valideren."); }
  else if (ext == ".spf" || ext == ".sbf" || ext == ".spf2") { format="Spire"; notes.add("Spire-bestand herkend en byte voor byte bewaard; versiegebonden decoder ontbreekt nog."); }
  else if (ext == ".nxs" || ext == ".nxp" || ext == ".nksf") { format="Nexus / NKS"; notes.add("Presetbestand bewaard. Gelicentieerde expansiesamples en de Nexus-engine zitten niet automatisch in dit bestand."); }
  else notes.add("Onbekend presetformaat; originele bytes zijn bewaard.");
  importedPreset = juce::ValueTree("ImportedPreset");
  importedPreset.setProperty("sourceFormat",format,nullptr); importedPreset.setProperty("sourceFileName",file.getFileName(),nullptr);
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
 juce::Synthesiser synth;
};
class UniversalEditor final:public juce::AudioProcessorEditor{
public:
 explicit UniversalEditor(UniversalProcessor& p):AudioProcessorEditor(p),proc(p){
  setSize(680,485); title.setText("UNIVERSAL SYNTH",juce::dontSendNotification);addAndMakeVisible(title);
  const char* ids[]={"V","C","D","A","R"}; const char* names[]={"Volume","Filter","Detune","Attack","Release"};
  for(int i=0;i<5;++i){sliders[i].setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);sliders[i].setTextBoxStyle(juce::Slider::TextBoxBelow,false,70,20);addAndMakeVisible(sliders[i]);labels[i].setText(names[i],juce::dontSendNotification);labels[i].setJustificationType(juce::Justification::centred);addAndMakeVisible(labels[i]);attach[i]=std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.state,ids[i],sliders[i]);}
  const char* styles[]={"EMOTIONAL","AGGRESSIVE","FULL"};for(int i=0;i<3;++i){buttons[i].setButtonText(styles[i]);addAndMakeVisible(buttons[i]);buttons[i].onClick=[this,i]{style(i);};}
  generate.setButtonText("GENERATE");addAndMakeVisible(generate);generate.onClick=[this]{auto r=juce::Random();set("V",r.nextFloat()*0.5f+0.4f);set("C",r.nextFloat()*14000+1500);set("D",r.nextFloat()*24);set("A",r.nextFloat()*0.25f);set("R",r.nextFloat()*2+0.2f);style(r.nextInt(3));};
  import.setButtonText("IMPORT PRESET");addAndMakeVisible(import);import.onClick=[this]{choosePreset();};
  status.setText(proc.getImportMessage(),juce::dontSendNotification);status.setJustificationType(juce::Justification::topLeft);status.setColour(juce::Label::textColourId,juce::Colour(0xffc7d0da));addAndMakeVisible(status);
 }
 void set(const char* id,float v){auto* q=proc.state.getParameter(id);q->setValueNotifyingHost(q->convertTo0to1(v));}
 void style(int i){set("M",float(i)*0.5f);if(i==0){set("A",0.18f);set("R",3.8f);set("D",18);set("C",6500);}else if(i==1){set("A",0.001f);set("R",0.22f);set("D",4);set("C",11000);}else{set("A",0.015f);set("R",1.1f);set("D",22);set("C",14500);}}
 void paint(juce::Graphics& g)override{g.fillAll(juce::Colour(0xff11151d));g.setColour(juce::Colour(0xff8ce6d0));g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(8),12,2);}
 void resized()override{title.setBounds(20,12,640,45);for(int i=0;i<5;++i){int x=22+i*130;labels[i].setBounds(x,75,120,24);sliders[i].setBounds(x,100,120,130);}for(int i=0;i<3;++i)buttons[i].setBounds(20+i*150,260,140,38);generate.setBounds(480,260,180,38);import.setBounds(20,315,180,38);status.setBounds(20,365,640,105);}
private:
 void choosePreset(){chooser=std::make_unique<juce::FileChooser>("Kies een synthpreset",juce::File{},"*.fxp;*.fxb;*.h2p;*.syx;*.mid;*.midi;*.SerumPreset;*.spf;*.sbf;*.spf2;*.nksf;*.nxs;*.nxp");chooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,[this](const juce::FileChooser& c){auto f=c.getResult();if(f.existsAsFile()){proc.importPreset(f);status.setText(proc.getImportMessage(),juce::dontSendNotification);}});}
 UniversalProcessor& proc;juce::Label title,status;juce::Slider sliders[5];juce::Label labels[5];std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach[5];juce::TextButton buttons[3],generate,import;std::unique_ptr<juce::FileChooser> chooser;
};
juce::AudioProcessorEditor* UniversalProcessor::createEditor(){return new UniversalEditor(*this);}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new UniversalProcessor();}
