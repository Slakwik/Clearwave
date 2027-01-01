#include "Enhancer.h"
#include "MotionStage.h"
#include "CharacterChain.h"
#include <cstdio>
#include <cmath>
using namespace clarity;
static double tone (const std::vector<float>& v, double f, double sr) {
    double c=0,s=0; size_t n0=v.size()/2; for (size_t i=n0;i<v.size();++i){double t=i/sr;c+=v[i]*std::cos(2*M_PI*f*t);s+=v[i]*std::sin(2*M_PI*f*t);}
    return 20*std::log10(std::sqrt(c*c+s*s)/(double)(v.size()-n0)*2+1e-12); }
static std::vector<float> run (double f, EnhanceParams p, double sr=48000) {
    Enhancer e; e.prepare (sr, 512, 1); std::vector<float> v ((size_t) sr*2);
    for (size_t i=0;i<v.size();++i) v[i]=(float)(0.3*std::sin(2*M_PI*f*i/sr));
    for (size_t pos=0;pos<v.size();pos+=512){ float* ch[1]={v.data()+pos}; e.process (ch,1,(int)std::min<size_t>(512,v.size()-pos),p);} return v; }
int main() {
    const double sr=48000; int fails=0;
    { EnhanceParams p; auto v=run(110,p); std::printf("off: 110Hz %.2f dB (expect -10.46)\n", tone(v,110,sr)); }
    { EnhanceParams p; p.sub=1; auto v=run(110,p); double s=tone(v,55,sr); std::printf("sub: 55Hz %.1f dB  110Hz %.1f dB %s\n", s, tone(v,110,sr), s>-30?"OK":"FAIL"); fails+= s>-30?0:1; }
    { EnhanceParams p; p.lowHarm=1; auto v=run(80,p); double h2=tone(v,160,sr),h3=tone(v,240,sr); std::printf("lowHarm: 2nd %.1f 3rd %.1f dB %s\n",h2,h3,(h2>-50||h3>-50)?"OK":"FAIL"); fails+=(h2>-50||h3>-50)?0:1; }
    { EnhanceParams p; p.midHarm=1; auto v=run(1000,p); double h2=tone(v,2000,sr),h3=tone(v,3000,sr); std::printf("midHarm: 2nd %.1f 3rd %.1f dB\n",h2,h3); }
    { EnhanceParams p; p.air=1; p.airFreq=9000; auto v=run(5000,p); double a=tone(v,10000,sr); std::printf("air: 10k from 5k tone %.1f dB %s\n",a,a>-45?"OK":"FAIL"); fails+=a>-45?0:1; }
    {   // Diagnosis: Air Regen on a "codec" signal (pink-ish noise low-passed at 16 kHz, -20 dBFS):
        // energy added above 16 kHz and in 10-16 kHz, relative to the 8-16 kHz band of the input
        auto bandDb = [&] (const std::vector<float>& v, double lo, double hi) {
            double e = 0; for (double f = lo; f < hi; f += 125.0) e += std::pow (10.0, tone (v, f, sr) / 10.0); return 10 * std::log10 (e + 1e-30); };
        std::vector<float> src ((size_t) sr * 2);
        {   // sum of sines 200 Hz..16 kHz, -3 dB/oct, random phases (deterministic)
            unsigned ph = 1; for (double f = 250.0; f < 16000.0; f += 125.0) { ph = ph * 1103515245u + 12345u; const double a = 0.02 / std::sqrt (f / 250.0), phi = (ph >> 8) * 1e-6;
                for (size_t i = 0; i < src.size(); ++i) src[i] += (float) (a * std::sin (2 * M_PI * f * i / sr + phi)); } }
        const double ref = bandDb (src, 8000, 16000);
        for (float airHz : { 15000.0f, 10000.0f })
        {
            EnhanceParams p; p.air = 1.0f; p.airFreq = airHz; Enhancer e; e.prepare (sr, 512, 1); auto v = src;
            for (size_t pos = 0; pos < v.size(); pos += 512) { float* ch[1] = { v.data() + pos }; e.process (ch, 1, (int) std::min<size_t> (512, v.size() - pos), p); }
            std::vector<float> d (v.size()); for (size_t i = 0; i < v.size(); ++i) d[i] = v[i] - src[i];
            const double top = bandDb (d, 16000, 20000) - ref;
            // a natural spectrum has its 16-20 kHz band roughly 6-12 dB below 8-16 kHz (was -18.6 dB: barely audible)
            std::printf ("air regen 100 %%, start %.0f kHz: added 16-20k %.1f dB, 10-16k %.1f dB (rel. input 8-16k) %s\n", airHz / 1000.0, top,
                         bandDb (d, 10000, 16000) - ref, (top > -10.0 && top < -2.0) ? "OK" : "FAIL");
            fails += (top > -10.0 && top < -2.0) ? 0 : 1;
        }
    }
    // ---- BandSplitter: every mode sums back to the (delayed / allpassed) input --------
    const char* mn[5] = { "MinPhase", "Analog", "Mixed", "Linear", "LowPreRing" };
    for (int mode = 0; mode < 5; ++mode) {
        double worst = 0, worstErr = 0;
        for (double f : { 40.0, 100.0, 300.0, 1000.0, 3000.0, 8000.0, 15000.0 }) {
            BandSplitter bs; bs.prepare (sr, 1, 3, 2048, 256);
            BandSplitter::Config c; c.mode = (XoverMode) mode; c.hz = { 120.0f, 1200.0f, 6000.0f }; bs.setConfig (c);
            const int D = bs.getLatency(); std::vector<float> x (48128), y (48128);
            for (size_t i = 0; i < x.size(); ++i) x[i] = (float) (0.3 * std::sin (2 * M_PI * f * i / sr));
            std::vector<std::vector<float>> b (4, std::vector<float> (256));
            for (size_t pos = 0; pos < x.size(); pos += 256) {
                const float* in[1] = { x.data() + pos }; float* bp[4][1] = { { b[0].data() }, { b[1].data() }, { b[2].data() }, { b[3].data() } };
                float* const* bpp[4] = { bp[0], bp[1], bp[2], bp[3] }; bs.process (in, 1, 256, bpp);
                for (int i = 0; i < 256; ++i) y[pos + i] = b[0][i] + b[1][i] + b[2][i] + b[3][i]; }
            worst = std::max (worst, std::abs (tone (y, f, sr) + 10.457));
            if (mode == 3) for (size_t i = (size_t) D + 1000; i < y.size(); ++i) worstErr = std::max (worstErr, (double) std::abs (y[i] - x[i - (size_t) D])); }
        const bool ok = worst < 0.05 && (mode != 3 || worstErr < 1e-4);
        std::printf ("split %-8s: sum flatness %.3f dB%s %s\n", mn[mode], worst, mode == 3 ? (" , exact-delay err " + std::to_string (worstErr)).c_str() : "", ok ? "OK" : "FAIL"); fails += ok ? 0 : 1; }
    // ---- 1.0.1 Low Pre-Ring: energy of the low bands that arrives > 1 ms before the impulse (centre D) ----
    {
        auto preRing = [&] (XoverMode mode, int band) {
            BandSplitter bs; bs.prepare (sr, 1, 3, 2048, 256);
            BandSplitter::Config c; c.mode = mode; c.hz = { 150.0f, 1200.0f, 6000.0f }; bs.setConfig (c);
            const int D = bs.getLatency(); const size_t n = 16384; std::vector<float> x (n, 0.0f), y (n);
            x[4096] = 1.0f;
            std::vector<std::vector<float>> b (4, std::vector<float> (256));
            for (size_t pos = 0; pos < n; pos += 256) {
                const float* in[1] = { x.data() + pos }; float* bp[4][1] = { { b[0].data() }, { b[1].data() }, { b[2].data() }, { b[3].data() } };
                float* const* bpp[4] = { bp[0], bp[1], bp[2], bp[3] }; bs.process (in, 1, 256, bpp);
                for (int i = 0; i < 256; ++i) y[pos + i] = b[(size_t) band][i]; }
            const size_t centre = 4096 + (size_t) D, guard = (size_t) (0.001 * sr);
            double pre = 0, all = 0;
            for (size_t i = 0; i < n; ++i) { all += (double) y[i] * y[i]; if (i + guard < centre) pre += (double) y[i] * y[i]; }
            return 10.0 * std::log10 (pre / std::max (all, 1e-30) + 1e-30); };
        const double l0 = preRing (XoverMode::Linear, 0), p0 = preRing (XoverMode::LowPreRing, 0);
        const double l1 = preRing (XoverMode::Linear, 1), p1 = preRing (XoverMode::LowPreRing, 1);
        const double l3 = preRing (XoverMode::Linear, 3), p3 = preRing (XoverMode::LowPreRing, 3);
        const bool ok = p0 < l0 - 30.0 && p1 < l1 - 10.0 && p0 < -60.0;
        std::printf ("low pre-ring: energy >1 ms early, band0 %.1f -> %.1f dB, band1 %.1f -> %.1f dB, band3 %.1f -> %.1f dB %s\n",
                     l0, p0, l1, p1, l3, p3, ok ? "OK" : "FAIL");
        fails += ok ? 0 : 1;
    }
    // band isolation (linear phase, 24 dB): 3 kHz tone mostly in band 2 (1.2k..6k)
    { BandSplitter bs; bs.prepare (sr, 1, 3, 2048, 256); BandSplitter::Config c; c.mode = XoverMode::Linear; c.hz = { 120.0f, 1200.0f, 6000.0f }; bs.setConfig (c);
      std::vector<std::vector<float>> acc (4); std::vector<std::vector<float>> b (4, std::vector<float> (256));
      for (int blk = 0; blk < 200; ++blk) { std::vector<float> x (256); for (int i = 0; i < 256; ++i) x[i] = (float) (0.3 * std::sin (2 * M_PI * 3000 * (blk * 256 + i) / sr));
          const float* in[1] = { x.data() }; float* bp[4][1] = { { b[0].data() }, { b[1].data() }, { b[2].data() }, { b[3].data() } }; float* const* bpp[4] = { bp[0], bp[1], bp[2], bp[3] };
          bs.process (in, 1, 256, bpp); for (int k = 0; k < 4; ++k) acc[k].insert (acc[k].end(), b[k].begin(), b[k].end()); }
      std::printf ("linear split 3k tone per band: %.1f %.1f %.1f %.1f dB\n", tone (acc[0], 3000, sr), tone (acc[1], 3000, sr), tone (acc[2], 3000, sr), tone (acc[3], 3000, sr)); }
    // ---- Motion ----
    auto runM = [&] (double f, MotionParams mp, int nch) {
        MotionStage m; m.prepare (sr, 512, nch, 2048, 256); juce::AudioBuffer<float> buf (nch, 512);
        std::vector<float> L ((size_t) sr*2), R ((size_t) sr*2);
        for (size_t pos=0; pos<L.size(); pos+=512) {
            for (int i=0;i<512;++i){ float x=(float)(0.3*std::sin(2*M_PI*f*(pos+i)/sr)); for(int c=0;c<nch;++c) buf.setSample(c,i,x);}
            m.process (buf.getArrayOfWritePointers(), nch, 512, mp);
            for (int i=0;i<512 && pos+i<L.size();++i){ L[pos+i]=buf.getSample(0,i); R[pos+i]=buf.getSample(nch-1,i);} }
        return std::make_tuple (L, R, m.getLatency()); };
    { MotionParams mp; auto [L,R,lat]=runM(1000,mp,2);
      double err=0; for (size_t i=(size_t)lat+2000;i<L.size();++i){ double ref=0.3*std::sin(2*M_PI*1000*(double)(i-lat)/sr); err=std::max(err,std::abs(L[i]-ref)); }
      std::printf("motion neutral: latency %d, max err vs delayed input %.2e %s\n", lat, err, err<1e-5?"OK":"FAIL"); fails+=err<1e-5?0:1; }
    { MotionParams mp; for(auto& b:mp.band) b.motion=1.0f; mp.band[2].spread=1; auto [L,R,lat]=runM(2000,mp,2);
      double d=0,e=0; for(size_t i=L.size()/2;i<L.size();++i){ d+=(L[i]-R[i])*(L[i]-R[i]); e+=L[i]*L[i]; }
      double sideDb=10*std::log10(d/e+1e-20); double lvl=tone(L,2000,sr);
      const bool ok = sideDb>-30&&sideDb<-3&&std::abs(lvl+10.46)<2.5;
      std::printf("motion full: L/R difference %.1f dB rel, 2k level %.1f dB %s\n", sideDb, lvl, ok?"OK":"FAIL"); fails += ok?0:1; }
    { MotionParams mp; for(auto& b:mp.band) b.levelDb=-12; mp.band[1].on=false; auto L=std::get<0>(runM(500,mp,1)); double l=tone(L,500,sr);
      std::printf("motion band off (low-mid) ignores its -12 dB: %.1f dB %s\n", l, std::abs(l+10.46)<1.0?"OK":"FAIL"); fails += std::abs(l+10.46)<1.0?0:1; }
    for (int mode = 0; mode < 4; ++mode) { double worst=0; for (double f : {60.0,150.0,400.0,1200.0,3000.0,6000.0,12000.0}) { MotionParams mp; mp.filter.mode=(XoverMode)mode; mp.band[1].lean=0.002f; auto L=std::get<0>(runM(f,mp,2)); worst=std::max(worst,std::abs(tone(L,f,sr)+10.46)); }
      std::printf("motion band split %-8s flatness: %.3f dB %s\n", mn[mode], worst, worst<0.1?"OK":"FAIL"); fails += worst<0.1?0:1; }
    // ---- Shaper ----
    auto runS = [&] (double f, double amp, ShaperParams sp, int lane, int nch = 1, int secs = 2, bool live = false) {
        ShaperStage st; st.prepare (sr, 512, nch, 2048, 256, live); juce::AudioBuffer<float> buf (nch, 512); std::vector<float> out;
        for (int b = 0; b < (int) (secs * sr / 512); ++b) { for (int i=0;i<512;++i) for (int c=0;c<nch;++c) buf.setSample(c,i,(float)(amp*std::sin(2*M_PI*f*(b*512+i)/sr)));
            st.process (buf.getArrayOfWritePointers(), nch, 512, sp, lane); for (int i=0;i<512;++i) out.push_back (buf.getSample(0,i)); }
        return std::make_pair (out, st.getLatency()); };
    { ShaperParams sp; auto [o,lat]=runS(1000,0.3,sp,3); double err=0; for (size_t i=(size_t)lat+2000;i<o.size();++i) err=std::max(err,std::abs(o[i]-0.3*std::sin(2*M_PI*1000*(double)(i-lat)/sr)));
      std::printf("shaper off: latency %d, max err %.2e %s\n", lat, err, err<1e-6?"OK":"FAIL"); fails += err<1e-6?0:1; }
    { ShaperParams sp; sp.band[1].on=true; sp.band[1].curve=Curve::Linear; sp.band[1].h2=1; auto o=runS(1000,0.3,sp,2).first;
      double h2=tone(o,2000,sr)-tone(o,1000,sr), h3=tone(o,3000,sr)-tone(o,1000,sr);
      std::printf("shaper 2nd harmonic gen: 2nd %.1f dB 3rd %.1f dB rel %s\n", h2, h3, (h2>-10&&h3<-30)?"OK":"FAIL"); fails += (h2>-10&&h3<-30)?0:1; }
    { ShaperParams sp; sp.band[1].on=true; sp.band[1].curve=Curve::Linear; sp.band[1].h3=1; auto o=runS(1000,0.3,sp,2).first;
      double h2=tone(o,2000,sr)-tone(o,1000,sr), h3=tone(o,3000,sr)-tone(o,1000,sr);
      std::printf("shaper 3rd harmonic gen: 2nd %.1f dB 3rd %.1f dB rel %s\n", h2, h3, (h3>-10&&h2<-30)?"OK":"FAIL"); fails += (h3>-10&&h2<-30)?0:1; }
    { ShaperParams sp; sp.band[1].on=true; sp.band[1].curve=Curve::Tanh; sp.band[1].driveDb=12; auto o=runS(1000,0.3,sp,2).first;
      double h2=tone(o,2000,sr)-tone(o,1000,sr), h3=tone(o,3000,sr)-tone(o,1000,sr);
      std::printf("shaper tanh sym: 2nd %.1f 3rd %.1f dB rel %s\n", h2, h3, (h2<-50&&h3>-30)?"OK":"FAIL"); fails += (h2<-50&&h3>-30)?0:1;
      sp.band[1].asym=true; sp.band[1].asymAmt=0.8f; o=runS(1000,0.3,sp,2).first; double a2=tone(o,2000,sr)-tone(o,1000,sr);
      double dc=0; for (size_t i=o.size()/2;i<o.size();++i) dc+=o[i]; dc/= (double)(o.size()/2);
      std::printf("shaper tanh asym: 2nd %.1f dB rel, DC %.1e %s\n", a2, dc, (a2>-35&&std::abs(dc)<1e-3)?"OK":"FAIL"); fails += (a2>-35&&std::abs(dc)<1e-3)?0:1; }
    {   // ADAA2 antiderivatives: d/dx F2 = F1 and d/dx F1 = curve, for every curve, incl. far outside the ceiling
        double worst1 = 0, worst2 = 0; const double h = 1e-5;
        for (int c = 0; c <= 5; ++c) for (double x = -12.3; x <= 12.3; x += 0.0137) {
            const Curve cv = (Curve) c;
            worst2 = std::max (worst2, std::abs ((adaa::F2 (cv, x + h) - adaa::F2 (cv, x - h)) / (2 * h) - adaa::F1 (cv, x)));
            worst1 = std::max (worst1, std::abs ((adaa::F1 (cv, x + h) - adaa::F1 (cv, x - h)) / (2 * h) - (double) ShaperStage::curve (cv, (float) x))); }
        const double li2 = adaa::li2Negative (-1.0) + 3.14159265358979323846 * 3.14159265358979323846 / 12.0;
        std::printf ("ADAA2 antiderivatives: F2'-F1 %.1e, F1'-f %.1e, Li2(-1) err %.1e %s\n", worst2, worst1, std::abs (li2),
                     (worst2 < 1e-6 && worst1 < 1e-5 && std::abs (li2) < 1e-14) ? "OK" : "FAIL");
        fails += (worst2 < 1e-6 && worst1 < 1e-5 && std::abs (li2) < 1e-14) ? 0 : 1; }
    for (int lane : {1, 3}) {   // CPU of the worst case: three tanh bands, stereo
        ShaperStage st; st.prepare (sr, 512, 2, 2048, 512); ShaperParams sp;
        for (auto& b : sp.band) { b.on = true; b.curve = Curve::Tanh; b.driveDb = 12; }
        juce::AudioBuffer<float> buf (2, 512); juce::Random rnd (1);
        const int blocks = (int) (10.0 * sr / 512);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        for (int k = 0; k < blocks; ++k) { for (int c = 0; c < 2; ++c) for (int i = 0; i < 512; ++i) buf.setSample (c, i, rnd.nextFloat() - 0.5f);
            st.process (buf.getArrayOfWritePointers(), 2, 512, sp, lane); }
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        std::printf ("shaper CPU, 3 tanh bands stereo, %dx: %.1f %% of one core\n", 1 << lane, ms / 100.0); }
    for (int lane : {0, 1, 3}) for (int adaaCurve : {2, 3}) {   // aliasing: clip of 9 kHz -> 3rd harmonic 27k aliases to 21k at 1x
        ShaperParams sp; sp.band[2].on=true; sp.band[2].curve=(Curve)adaaCurve; sp.band[2].driveDb=12; sp.xoverHz={150,2500};
        auto o=runS(9000,0.5,sp,lane).first;
        // ADAA2 on the residual; first-order ADAA on the whole band reached 19.9 / 66.9 / 86.7 dB (hard clip 1x/2x/8x)
        const double need = adaaCurve==2 ? (lane==0 ? 45.0 : lane==1 ? 72.0 : 95.0) : (lane==0 ? 40.0 : 100.0);
        const double rej = tone(o,9000,sr)-tone(o,21000,sr);
        std::printf("%s alias @21 kHz, %dx (ADAA2): %.1f dB below the fundamental %s\n", adaaCurve==2?"hard clip":"tanh", 1<<lane, rej, rej>need?"OK":"FAIL");
        fails += rej>need?0:1; }
    {   // 1.5.0: LIVE now runs the shaper at 2x with a polyphase IIR half-band (before: no oversampling)
        ShaperParams sp; sp.band[2].on=true; sp.band[2].curve=Curve::HardClip; sp.band[2].driveDb=12; sp.xoverHz={150,2500};
        auto [o1, l1] = runS (9000, 0.5, sp, 0, 1, 2, true);
        auto [o2, l2] = runS (9000, 0.5, sp, 1, 1, 2, true);
        const double r1 = tone(o1,9000,sr)-tone(o1,21000,sr), r2 = tone(o2,9000,sr)-tone(o2,21000,sr);
        std::printf("LIVE hard clip alias @21 kHz: 1x %.1f dB -> 2x IIR %.1f dB, latency %d samples %s\n", r1, r2, l2, (r2 > r1 + 15 && l2 < 16) ? "OK" : "FAIL");
        fails += (r2 > r1 + 15 && l2 < 16) ? 0 : 1; }
    for (int lane : {0, 1}) for (double f : {12000.0, 16000.0, 20000.0}) {   // an active band below its ceiling must stay flat
        ShaperParams sp; sp.band[2].on=true; sp.band[2].curve=Curve::SoftClip; sp.xoverHz={150,2500};
        ShaperParams off; auto o=runS(f,0.05,sp,lane).first, r=runS(f,0.05,off,lane).first;
        // first-order ADAA on the whole band lost -3.0/-6.0/-11.7 dB (1x) and -0.7/-1.3/-2.0 dB (2x) here
        const double d = tone(o,f,sr)-tone(r,f,sr);
        std::printf("soft clip band, linear region, %dx: %5.0f Hz %+.2f dB vs. band off %s\n", 1<<lane, f, d, std::abs(d)<0.05?"OK":"FAIL");
        fails += std::abs(d)<0.05?0:1; }
    { ShaperParams sp; sp.clipOn=true; sp.clipMode=1; sp.clipDb=-6; sp.lookMs=1.5f; auto o=runS(200,0.9,sp,2).first; double pk=0; for (size_t i=o.size()/2;i<o.size();++i) pk=std::max(pk,(double)std::abs(o[i]));
      std::printf("look-ahead clip-limiter 1.5 ms: peak %.2f dBFS (ceiling -6) %s\n", 20*std::log10(pk), 20*std::log10(pk)<-5.9?"OK":"FAIL"); fails += 20*std::log10(pk)<-5.9?0:1; }
    // CharacterChain: every lane same latency, neutral pass-through
    for (int lane = 0; lane < 4; ++lane) {
        CharacterChain ch; ch.prepare (sr, 512, 2); juce::AudioBuffer<float> buf (2, 512); const int lat = ch.getLatencySamples();
        std::vector<float> out;
        for (int b = 0; b < 200; ++b) { for (int i=0;i<512;++i){ float x=(float)(0.3*std::sin(2*M_PI*1000*(b*512+i)/sr)); buf.setSample(0,i,x); buf.setSample(1,i,x);}
            ch.process (buf, 2, lane, EnhanceParams{}, true, MotionParams{}, ShaperParams{}, true); for (int i=0;i<512;++i) out.push_back (buf.getSample(0,i)); }
        double err=0; for (size_t i=(size_t)lat+4000;i<out.size();++i){ double ref=0.3*std::sin(2*M_PI*1000*(double)(i-lat)/sr); err=std::max(err,std::abs(out[i]-ref)); }
        std::printf("chain lane %dx: latency %d, max err %.4f %s\n", 1<<lane, lat, err, err<0.01?"OK":"FAIL"); fails += err<0.01?0:1; }

    // ------------------------------------------------------------ 1.5: SHAPER hub (dynamics, harmonics, matrix)
    auto runHub = [&] (const std::vector<float>& L, const std::vector<float>& R, ShaperParams sp, int lane) {
        ShaperStage st; st.prepare (sr, 512, 2, 2048, 256, false);
        std::vector<float> oL (L), oR (R);
        for (size_t pos = 0; pos + 512 <= L.size(); pos += 512) { float* ch[2] = { oL.data() + pos, oR.data() + pos }; st.process (ch, 2, 512, sp, lane); }
        return std::make_pair (oL, oR); };
    auto rmsDb = [] (const std::vector<float>& v, size_t a, size_t b) { double e=0; for (size_t i=a;i<b;++i) e+=(double)v[i]*v[i]; return 10*std::log10(e/(double)(b-a)+1e-30); };
    auto sine = [&] (double f, double amp, double ph = 0.0) { std::vector<float> v ((size_t) sr * 2); for (size_t i=0;i<v.size();++i) v[i]=(float)(amp*std::sin(2*M_PI*f*i/sr+ph)); return v; };
    {   // dynamics: downward and upward on the mid band (mmCompressor core)
        auto loud = sine (1000, 0.5), soft = sine (1000, 0.01);
        ShaperParams down; down.band[1].dynOn = true; down.band[1].dynThrDb = -24; down.band[1].dynRatio = 4;
        ShaperParams up = down; up.band[1].dynDir = 1; up.band[1].dynRatio = 2;
        const auto ref1 = runHub (loud, loud, ShaperParams{}, 0).first, o1 = runHub (loud, loud, down, 0).first;
        const auto ref2 = runHub (soft, soft, ShaperParams{}, 0).first, o2 = runHub (soft, soft, up, 0).first;
        const size_t a = (size_t) sr, b = (size_t) sr * 2 - 600;
        const double d1 = rmsDb (o1,a,b) - rmsDb (ref1,a,b), d2 = rmsDb (o2,a,b) - rmsDb (ref2,a,b);
        const bool ok = d1 < -9 && d1 > -16 && d2 > 5 && d2 < 11;
        std::printf("hub dynamics: downward 4:1 @ -24 dB on -6 dBFS: %+.1f dB, upward 2:1 on -40 dBFS: %+.1f dB %s\n", d1, d2, ok?"OK":"FAIL"); fails += ok?0:1;
        // DUAL with separate ratios (1.5.1): down 4:1 + up 2:1 at once gives each branch on its own signal
        ShaperParams dual = down; dual.band[1].dynDir = 2; dual.band[1].dynRatio = 4; dual.band[1].dynUpRatio = 2;
        const double e1 = rmsDb (runHub (loud, loud, dual, 0).first,a,b) - rmsDb (ref1,a,b), e2 = rmsDb (runHub (soft, soft, dual, 0).first,a,b) - rmsDb (ref2,a,b);
        const bool okD = std::abs (e1 - d1) < 0.3 && std::abs (e2 - d2) < 0.3;
        std::printf("hub dynamics DUAL (down 4:1 + up 2:1 at once): loud %+.1f dB, soft %+.1f dB %s\n", e1, e2, okD?"OK":"FAIL"); fails += okD?0:1;
        // UP FLOOR (1.5.2): -40 dBFS sits above the default floor (-60) -> lifted as before; with the floor at -30
        // the level is 10 dB below it -> lift almost gone; a -80 dBFS noise floor is not lifted with the default
        ShaperParams fl = up; fl.band[1].dynFloorDb = -30;
        const double f1 = rmsDb (runHub (soft, soft, fl, 0).first,a,b) - rmsDb (ref2,a,b);
        auto hiss = sine (1000, 0.0001); const auto refH = runHub (hiss, hiss, ShaperParams{}, 0).first;
        const double f2 = rmsDb (runHub (hiss, hiss, up, 0).first,a,b) - rmsDb (refH,a,b);
        const bool okF = f1 < 2.0 && f1 >= -0.01 && std::abs (f2) < 0.1;
        std::printf("hub UP FLOOR: -40 dBFS with floor -30: %+.1f dB (was %+.1f), -80 dBFS with floor -60: %+.2f dB %s\n", f1, d2, f2, okF?"OK":"FAIL"); fails += okF?0:1;
    }
    {   // harmonics (single control): odd = symmetric, even = even only (twin shaper), both = asymmetric
        auto x = sine (1000, 0.4);
        double h2[3], h3[3];
        for (int m = 0; m < 3; ++m) {
            ShaperParams sp; sp.band[1].on = true; sp.band[1].curve = Curve::Tanh; sp.band[1].driveDb = 12; sp.band[1].harm = m;
            sp.band[1].asym = m != 0; sp.band[1].asymAmt = 0.6f;
            auto o = runHub (x, x, sp, 2).first; o.resize ((size_t) sr * 2 - 600);
            h2[m] = tone (o, 2000, sr) - tone (o, 1000, sr); h3[m] = tone (o, 3000, sr) - tone (o, 1000, sr); }
        const bool ok = h2[0] < -70 && h3[0] > -40 && h2[1] > -50 && h3[1] < h3[0] - 30 && h2[2] > -50 && h3[2] > -40;
        std::printf("hub harmonics (H2 / H3 rel. fundamental): odd %.0f/%.0f, even %.0f/%.0f, both %.0f/%.0f dB %s\n",
                    h2[0], h3[0], h2[1], h3[1], h2[2], h3[2], ok?"OK":"FAIL"); fails += ok?0:1;
    }
    {   // per-band transient shaper: attack on the mid band lifts onsets of a mid drum, a low drum is untouched
        std::vector<float> D ((size_t) sr * 2, 0.0f), B ((size_t) sr * 2, 0.0f);
        for (double t0 = 0.25; t0 < 1.9; t0 += 0.5) { const size_t a=(size_t)(t0*sr);
            for (size_t i=0;i<(size_t)(0.3*sr) && a+i<D.size();++i) { const double e = std::exp(-(double)i/(0.06*sr));
                D[a+i]=(float)(0.4*e*std::sin(2*M_PI*1000*i/sr));
                const double fade = std::min (1.0, (double) i / (0.01 * sr));   // soft 10 ms onset: no click energy above the crossover
                B[a+i]=(float)(0.4*e*fade*fade*std::sin(2*M_PI*60*i/sr)); } }
        int lat = 0; { ShaperStage t; t.prepare (sr, 512, 2, 2048, 256, false); lat = t.getLatency(); }
        auto onset = [&] (const std::vector<float>& v) { double e=0; size_t c=0;
            for (double t0 = 0.75; t0 < 1.9; t0 += 0.5) for (size_t i=(size_t)(t0*sr)+(size_t)lat; i<(size_t)((t0+0.005)*sr)+(size_t)lat; ++i) { e+=(double)v[i]*v[i]; ++c; }
            return 10*std::log10(e/(double)c+1e-30); };
        ShaperParams sp; sp.band[1].trAttack = 1.0f;
        const double dMid = onset (runHub (D, D, sp, 0).first) - onset (runHub (D, D, ShaperParams{}, 0).first);
        auto body = [&] (const std::vector<float>& v) { double e=0; size_t c=0;   // the low drum's energy (its 60 Hz body)
            for (double t0 = 0.75; t0 < 1.9; t0 += 0.5) for (size_t i=(size_t)(t0*sr)+(size_t)lat; i<(size_t)((t0+0.2)*sr)+(size_t)lat; ++i) { e+=(double)v[i]*v[i]; ++c; }
            return 10*std::log10(e/(double)c+1e-30); };
        const double dLow = body (runHub (B, B, sp, 0).first) - body (runHub (B, B, ShaperParams{}, 0).first);
        const bool ok = dMid > 2.0 && std::abs (dLow) < 0.5;   // the rest is the 60 Hz leaking through the crossover slope
        std::printf("hub transient per band: mid attack +100 %% -> mid drum onset %+.1f dB, low drum body %+.2f dB %s\n", dMid, dLow, ok?"OK":"FAIL");
        fails += ok?0:1;
    }
    {   // 1.5.1 auto release: after a short loud burst the quiet part recovers faster; auto attack catches sharp onsets
        std::vector<float> X ((size_t) sr * 2, 0.0f);
        for (double t0 = 0.25; t0 < 1.8; t0 += 0.4) { const size_t a=(size_t)(t0*sr);
            for (size_t i=0;i<(size_t)(0.35*sr) && a+i<X.size();++i) X[a+i]=(float)((i < (size_t)(0.005*sr) ? 0.8 : 0.01)*std::sin(2*M_PI*1000*i/sr)); }
        int lat = 0; { ShaperStage t; t.prepare (sr, 512, 2, 2048, 256, false); lat = t.getLatency(); }
        auto win = [&] (const std::vector<float>& v, double from, double to) { double e=0; size_t c=0;
            for (double t0 = 0.65; t0 < 1.8; t0 += 0.4) for (size_t i=(size_t)((t0+from)*sr)+(size_t)lat; i<(size_t)((t0+to)*sr)+(size_t)lat && i<v.size(); ++i) { e+=(double)v[i]*v[i]; ++c; }
            return 10*std::log10(e/std::max<size_t>(c,1)+1e-30); };
        ShaperParams fixed; fixed.band[1].dynOn = true; fixed.band[1].dynThrDb = -30; fixed.band[1].dynRatio = 8; fixed.band[1].dynAttMs = 30; fixed.band[1].dynRelMs = 200;
        ShaperParams fastA = fixed; fastA.band[1].dynAttMs = 1;      // release comparison: both catch the burst
        ShaperParams autoR = fastA; autoR.band[1].dynAutoRel = true;
        ShaperParams autoA = fixed; autoA.band[1].dynAutoAtt = true;
        const auto ref = runHub (X, X, ShaperParams{}, 0).first, oF = runHub (X, X, fixed, 0).first, oFa = runHub (X, X, fastA, 0).first;
        const auto oR = runHub (X, X, autoR, 0).first, oA = runHub (X, X, autoA, 0).first;
        const double recF = win (oFa,0.02,0.08) - win (ref,0.02,0.08), recR = win (oR,0.02,0.08) - win (ref,0.02,0.08);
        const double onF = win (oF,0,0.004) - win (ref,0,0.004), onA = win (oA,0,0.004) - win (ref,0,0.004);
        const bool ok = recR > recF + 2.0 && onA < onF - 1.5;
        std::printf("dynamics auto release: quiet part after a burst %.1f dB (fixed 200 ms) -> %.1f dB (auto); auto attack onset %.1f dB (fixed 30 ms) -> %.1f dB (auto) %s\n",
                    recF, recR, onF, onA, ok?"OK":"FAIL"); fails += ok?0:1;
    }
    {   // matrix: mid only leaves the side signal untouched and vice versa
        auto L = sine (1000, 0.4), R = sine (1000, 0.25, 0.9);
        // Linear-phase split: its band sum is a pure delay, so the neutral reference is bit-comparable.
        // (Min-phase crossovers add an allpass to the whole signal once a band is active - expected, not M/S leakage;
        //  since 1.0.0 the default Mixed split of 250 Hz makes the 150 Hz crossover min phase.)
        ShaperParams base; base.filter.mode = XoverMode::Linear;
        auto ref = runHub (L, R, base, 0);
        double errS = 0, errM = 0, chgM = 0, chgS = 0;
        for (float msb : { 1.0f, -1.0f }) {
            ShaperParams sp = base; sp.band[1].on = true; sp.band[1].curve = Curve::HardClip; sp.band[1].driveDb = 12; sp.band[1].msBias = msb;
            auto o = runHub (L, R, sp, 0);
            for (size_t i = (size_t) sr; i < (size_t) sr * 2 - 600; ++i) {
                const double m = 0.5*(o.first[i]+o.second[i]) - 0.5*(ref.first[i]+ref.second[i]);
                const double sd = 0.5*(o.first[i]-o.second[i]) - 0.5*(ref.first[i]-ref.second[i]);
                if (msb > 0) { errS = std::max (errS, std::abs (sd)); chgM = std::max (chgM, std::abs (m)); }
                else         { errM = std::max (errM, std::abs (m));  chgS = std::max (chgS, std::abs (sd)); } } }
        const bool ok = errS < 1e-5 && errM < 1e-5 && chgM > 0.01 && chgS > 0.01;
        std::printf("hub matrix: mid only -> side change %.1e (mid change %.3f), side only -> mid change %.1e (side change %.3f) %s\n", errS, chgM, errM, chgS, ok?"OK":"FAIL");
        fails += ok?0:1;
    }
    {   // matrix: transient only / sustain only with a hard downward compressor on drum-like bursts
        std::vector<float> D ((size_t) sr * 2, 0.0f);
        for (double t0 = 0.25; t0 < 1.9; t0 += 0.5) { const size_t a=(size_t)(t0*sr);
            for (size_t i=0;i<(size_t)(0.4*sr) && a+i<D.size();++i) D[a+i]=(float)(0.6*std::exp(-(double)i/(0.1*sr))*std::sin(2*M_PI*1000*i/sr)); }
        auto ref = runHub (D, D, ShaperParams{}, 0).first;
        int lat = 0; { ShaperStage t; t.prepare (sr, 512, 2, 2048, 256, false); lat = t.getLatency(); }
        auto win = [&] (const std::vector<float>& v, double from, double to) { double e=0; size_t c=0;
            for (double t0 = 0.75; t0 < 1.9; t0 += 0.5) for (size_t i=(size_t)((t0+from)*sr)+(size_t)lat; i<(size_t)((t0+to)*sr)+(size_t)lat && i<v.size(); ++i) { e+=(double)v[i]*v[i]; ++c; }
            return 10*std::log10(e/std::max<size_t>(c,1)+1e-30); };
        double att[3], sus[3];
        float tsb[3] = { 0.0f, 1.0f, -1.0f };
        for (int k = 0; k < 3; ++k) { ShaperParams sp; sp.band[1].dynOn = true; sp.band[1].dynThrDb = -30; sp.band[1].dynRatio = 8; sp.band[1].dynAttMs = 0.5f; sp.band[1].dynRelMs = 50; sp.band[1].tsBias = tsb[k];
            auto o = runHub (D, D, sp, 0).first; att[k] = win (o,0,0.004) - win (ref,0,0.004); sus[k] = win (o,0.15,0.3) - win (ref,0.15,0.3); }
        const bool ok = sus[0] < -6 && std::abs (sus[1]) < std::abs (sus[0]) * 0.3 && std::abs (att[2]) < std::abs (att[0]) * 0.5 + 0.5;
        std::printf("hub matrix trans/sus (compressor): full %.1f/%.1f dB, transient only %.1f/%.1f dB, sustain only %.1f/%.1f dB (onset/tail) %s\n",
                    att[0], sus[0], att[1], sus[1], att[2], sus[2], ok?"OK":"FAIL"); fails += ok?0:1;
    }
    std::printf(fails?"FAIL\n":"ENHANCE OK\n"); return fails; }
