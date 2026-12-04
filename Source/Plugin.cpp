#include <juce_audio_utils/juce_audio_utils.h>
#include <cmath>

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
 void getStateInformation(juce::MemoryBlock& d)override{auto x=state.copyState().createXml();copyXmlToBinary(*x,d);}
 void setStateInformation(const void* d,int n)override{if(auto x=getXmlFromBinary(d,n))state.replaceState(juce::ValueTree::fromXml(*x));}
 juce::Synthesiser synth;
};
class UniversalEditor final:public juce::AudioProcessorEditor{
public:
 explicit UniversalEditor(UniversalProcessor& p):AudioProcessorEditor(p),proc(p){
  setSize(680,390); title.setText("UNIVERSAL SYNTH",juce::dontSendNotification);addAndMakeVisible(title);
  const char* ids[]={"V","C","D","A","R"}; const char* names[]={"Volume","Filter","Detune","Attack","Release"};
  for(int i=0;i<5;++i){sliders[i].setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);sliders[i].setTextBoxStyle(juce::Slider::TextBoxBelow,false,70,20);addAndMakeVisible(sliders[i]);labels[i].setText(names[i],juce::dontSendNotification);labels[i].setJustificationType(juce::Justification::centred);addAndMakeVisible(labels[i]);attach[i]=std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(p.state,ids[i],sliders[i]);}
  const char* styles[]={"EMOTIONAL","AGGRESSIVE","FULL"};for(int i=0;i<3;++i){buttons[i].setButtonText(styles[i]);addAndMakeVisible(buttons[i]);buttons[i].onClick=[this,i]{style(i);};}
  generate.setButtonText("GENERATE");addAndMakeVisible(generate);generate.onClick=[this]{auto r=juce::Random();set("V",r.nextFloat()*0.5f+0.4f);set("C",r.nextFloat()*14000+1500);set("D",r.nextFloat()*24);set("A",r.nextFloat()*0.25f);set("R",r.nextFloat()*2+0.2f);style(r.nextInt(3));};
 }
 void set(const char* id,float v){auto* q=proc.state.getParameter(id);q->setValueNotifyingHost(q->convertTo0to1(v));}
 void style(int i){set("M",float(i)*0.5f);if(i==0){set("A",0.18f);set("R",3.8f);set("D",18);set("C",6500);}else if(i==1){set("A",0.001f);set("R",0.22f);set("D",4);set("C",11000);}else{set("A",0.015f);set("R",1.1f);set("D",22);set("C",14500);}}
 void paint(juce::Graphics& g)override{g.fillAll(juce::Colour(0xff11151d));g.setColour(juce::Colour(0xff8ce6d0));g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(8),12,2);}
 void resized()override{title.setBounds(20,12,640,45);for(int i=0;i<5;++i){int x=22+i*130;labels[i].setBounds(x,75,120,24);sliders[i].setBounds(x,100,120,130);}for(int i=0;i<3;++i)buttons[i].setBounds(30+i*215,270,195,42);generate.setBounds(180,330,320,42);}
private:
 UniversalProcessor& proc;juce::Label title;juce::Slider sliders[5];juce::Label labels[5];std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach[5];juce::TextButton buttons[3],generate;
};
juce::AudioProcessorEditor* UniversalProcessor::createEditor(){return new UniversalEditor(*this);}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new UniversalProcessor();}
