import AVFoundation
import Accelerate

// 12 spectral features, 16 tanh units, sigmoid confidence.
private func infer(_ x:[Float])->Float {
    var y=netD[0]
    for i in 0..<16 {
        var t=netB[i]
        for j in 0..<12 {t += x[j]*netW[12*i+j]}
        y += netV[i]*tanhf(t)
    }
    return 1/(1+expf(-y))
}
private struct Spectrum {
    var re=[Float](repeating:0,count:1024)
    var im=[Float](repeating:0,count:1024)
    mutating func fft(_ plan:FFTSetup,_ direction:FFTDirection) {
        re.withUnsafeMutableBufferPointer { a in
            im.withUnsafeMutableBufferPointer { b in
                var z=DSPSplitComplex(realp:a.baseAddress!,imagp:b.baseAddress!)
                vDSP_fft_zip(plan,&z,1,10,direction)
            }
        }
    }
}
func suppress(_ input:URL,_ dest:URL,_ strength:Double, shimmer:Double = 0, focus:Int = 0, _ progress:(Double)->Void) throws -> [Int] {
    let source=try AVAudioFile(forReading:input)
    let fmt=source.processingFormat, n=Int(fmt.channelCount), rate=fmt.sampleRate
    guard (1...2).contains(n),rate>=22050,rate<=96000,source.length>0,
          let buf=AVAudioPCMBuffer(pcmFormat:fmt,frameCapacity:512),let data=buf.floatChannelData,
          let plan=vDSP_create_fftsetup(10,FFTRadix(kFFTRadix2)) else {throw AudioError.unsupported}
    defer {vDSP_destroy_fftsetup(plan)}
    let ms = n==2 && focus != 0
    let selected = focus==1 ? 0 : 1
    let writer=try AVAudioFile(forWriting:dest,settings:fmt.settings.merging([AVLinearPCMIsNonInterleaved:false]){_,new in new})
    let win=(0..<1024).map {Float(sin(Double.pi*Double($0)/1024))}
    let zeros=[Float](repeating:0,count:513)
    var spectra=Array(repeating:Spectrum(),count:n)
    var last=Array(repeating:zeros,count:n),tail=last
    var history=Array(repeating:zeros,count:6),power=zeros,mask=zeros
    var features=[Float](repeating:0,count:12)
    var slow=zeros, sparkle=zeros, combined=zeros
    var prevHigh:Float=0
    let fall=Float(exp(-512/(rate*0.065))), averaging=Float(1-exp(-512/(rate*0.18)))
    let strengthHF=Float(shimmer)
    let sideScale:Float=0.70710678
    var frame=0,hits=Array(repeating:0,count:200)
    let lo=Int(ceil(4100*1024/rate)),hi=min(503,Int(15000*1024/rate))
    while Int64(frame-1)*512<source.length {
        if frame%64==0 {try Task.checkCancellation();progress(min(1,Double(frame*512)/Double(source.length)))}
        buf.frameLength=0
        if source.framePosition<source.length {try source.read(into:buf,frameCount:512)}
        let valid=Int(buf.frameLength)
        for k in 0...512 {power[k]=0;mask[k] *= 0.62}
        for c in 0..<n {
            for j in 0..<512 {
                var x:Float=j<valid ? data[c][j] : 0
                if ms && j<valid {x=(data[0][j]+(c==0 ? data[1][j] : -data[1][j]))*sideScale}
                spectra[c].re[j]=last[c][j]*win[j]
                spectra[c].re[j+512]=x*win[j+512]
                spectra[c].im[j]=0; spectra[c].im[j+512]=0
                last[c][j]=x
            }
            spectra[c].fft(plan,FFTDirection(FFT_FORWARD))
            if ms && c != selected {continue}
            for k in 0...512 {
                let a=spectra[c].re[k],b=spectra[c].im[k]
                power[k] += a*a+b*b
            }
        }
        let h=frame%6
        for k in 0...512 {history[h][k]=logf(power[k]+1e-10)}
        var detected=false
        if strength>0 && frame>=6 && valid>0 {
            for k in lo...hi where power[k]>0.004 && power[k]>power[k-1] && power[k]>power[k+1] {
                let peak=history[h][k]
                for (j,offset) in [-8,-4,-2,-1,1,2,4,8].enumerated() {features[j]=(peak-history[h][k+offset])*0.25}
                features[8]=(peak-history[(frame-1)%6][k])*0.25
                features[9]=(peak-history[(frame-5)%6][k])*0.25
                features[10]=(peak-history[h][k/2])*0.25
                features[11]=Float(Double(k)*rate/48000/200-1)
                let score=infer(features)
                if score>0.90 {
                    detected=true
                    let depth=Float(strength)*0.68*min(1,(score-0.90)*14)
                    mask[k]=max(mask[k],depth)
                    mask[k-1]=max(mask[k-1],depth*0.68)
                    mask[k+1]=max(mask[k+1],depth*0.68)
                }
            }
        }
        // Detect isolated, rapidly changing ridges above the local spectral envelope.
        // Leave the leading edge of broadband transients and sustained tones alone.
        if shimmer>0 {
            var high:Float=0
            for k in lo...hi {high+=power[k]}
            let onset = high>max(0.01,prevHigh*3)
            prevHigh=high
            for k in lo...hi {
                let e=power[k]
                let local=(power[k-5]+power[k-4]+power[k-3]+power[k+3]+power[k+4]+power[k+5])/6
                let prominence=max(0,min(1,(e/(local+0.0008)-2.5)/9))
                let change=max(0,min(1,(e/(slow[k]+0.0008)-1.2)/5))
                slow[k] += averaging*(e-slow[k])
                let target:Float = (onset || frame<5 || valid==0) ? 0 : 0.62*strengthHF*prominence*change
                sparkle[k]=max(sparkle[k]*fall,target)
                if target>0.10 {detected=true}
            }
        }
        for k in lo-1...hi+1 {
            let smooth=max(sparkle[k],0.55*max(sparkle[k-1],sparkle[k+1]))
            combined[k]=max(mask[k],smooth)
        }
        if detected {hits[min(199,(frame-1)*512*200/Int(source.length))]+=1}
        buf.frameLength=512
        for c in 0..<n {
            for k in (lo-1)...(hi+1) {
                let mult:Float=(ms && c != selected) ? 1 : 1-combined[k]
                spectra[c].re[k] *= mult; spectra[c].im[k] *= mult
                spectra[c].re[1024-k] *= mult; spectra[c].im[1024-k] *= mult
            }
            spectra[c].fft(plan,FFTDirection(FFT_INVERSE))
            for j in 0..<512 {
                data[c][j]=tail[c][j]+spectra[c].re[j]*win[j]/1024
                tail[c][j]=spectra[c].re[j+512]*win[j+512]/1024
            }
        }
        if ms {
            for j in 0..<512 {
                let mid=data[0][j],side=data[1][j]
                data[0][j]=(mid+side)*sideScale
                data[1][j]=(mid-side)*sideScale
            }
        }
        if frame>0 {
            buf.frameLength=AVAudioFrameCount(min(512,source.length-Int64(frame-1)*512))
            try writer.write(from:buf)
        }
        frame+=1
    }
    return hits
}
