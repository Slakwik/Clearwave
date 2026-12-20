import AVFoundation
import os

// Shared by the real-time and file renderers.
struct EQTarget {
    var limits=Bands.zero
    let threshold:Bands
    init(_ settings:Advanced) {
        for k in 0..<5 {limits[k]=1-pow(10,-settings.depth[k]*6/20)}
        threshold=settings.threshold*pow(2,1-2*settings.sensitivity)
    }
}
struct EQDetector {
    var envelope=Bands.zero, reference=Bands.zero, cut=Bands.zero
    let coeff:Bands, release:Bands
    init(_ rate:Double) {
        coeff=Bands(0.00055,0.0012,0.003,0.006,0.003,0,0,0)*(48000/rate)
        release=Bands(repeating:1-exp(-1/(rate*0.075)))
    }
    mutating func next(_ squares:Bands,_ raw:Double,_ settings:EQTarget)->Bands {
        envelope += (squares-envelope)*coeff
        reference += (Bands(repeating:raw)-reference)*coeff
        let ratio=envelope/((reference+0.000003)*settings.threshold)
        let target=settings.limits*((ratio-0.65)/1.8).clamped(lowerBound:.zero,upperBound:Bands(repeating:1))
        let speed=release.replacing(with:coeff,where:target .> cut)
        cut += (target-cut)*speed
        return cut
    }
}
private struct LiveState {
    var settings:EQTarget
    var dry:Bool
    var match:Bool
    var position=0
    var seek:Int?
}
private final class Stream {
    let audio:AVAudioPCMBuffer
    let rate:Double
    let lock:OSAllocatedUnfairLock<LiveState>
    var params:LiveState
    var left:Bank,right:Bank, detector:EQDetector
    var frame=0
    var wet=1.0, dryGain=1.0, ref=0.0, processed=0.0
    let blend:Double, average:Double
    init(_ pcm:AVAudioPCMBuffer,_ settings:Advanced) {
        audio=pcm
        rate=pcm.format.sampleRate
        params=LiveState(settings:EQTarget(settings),dry:false,match:true)
        lock=OSAllocatedUnfairLock(initialState:params)
        left=Bank(rate);right=Bank(rate);detector=EQDetector(rate)
        blend=1-exp(-1/(0.005*rate));average=1-exp(-1/(0.5*rate))
    }
    func fill(_ count:Int,_ buffers:UnsafeMutableAudioBufferListPointer) {
        // Never block the audio thread on a slider gesture.
        if let snapshot=lock.withLockIfAvailable({ state in
            let snapshot=state
            state.seek=nil
            return snapshot
        }) {
            params=snapshot
            if let jump=snapshot.seek {
                frame=jump;left=Bank(rate);right=Bank(rate);detector=EQDetector(rate)
                ref=0;processed=0;wet=params.dry ? 0 : 1
            }
        }
        let src=audio.floatChannelData!,stereo=audio.format.channelCount==2
        let l=buffers[0].mData!.assumingMemoryBound(to:Float.self)
        let r=buffers[1].mData!.assumingMemoryBound(to:Float.self)
        let end=Int(audio.frameLength)
        let target=params.dry ? 0.0 : 1.0
        let matchGain=params.match ? min(1,max(0.5,sqrt((processed+1e-8)/(ref+1e-8)))) : 1
        for i in 0..<count {
            guard frame<end else {l[i]=0;r[i]=0;continue}
            let x=Double(src[0][frame]),y=stereo ? Double(src[1][frame]) : 0
            let a=left.split(x),b=stereo ? right.split(y) : Bands.zero
            let power=x*x+y*y
            let cut=detector.next(a*a+b*b,power,params.settings)
            let u=x-(a*cut).sum(),v=y-(b*cut).sum()
            ref += average*(power-ref)
            processed += average*(u*u+v*v-processed)
            wet += blend*(target-wet)
            dryGain += blend*(matchGain-dryGain)
            l[i]=Float(u*wet+x*dryGain*(1-wet))
            r[i]=stereo ? Float(v*wet+y*dryGain*(1-wet)) : l[i]
            frame+=1
        }
        _=lock.withLockIfAvailable { $0.position=frame }
    }
}

final class LivePlayer {
    let engine=AVAudioEngine()
    private let stream:Stream
    private let source:AVAudioSourceNode
    static func read(_ url:URL) throws -> AVAudioPCMBuffer {
        let f=try AVAudioFile(forReading:url)
        guard f.length>0, f.length*Int64(f.processingFormat.channelCount)<Int64(UInt32.max)/4,
              let pcm=AVAudioPCMBuffer(pcmFormat:f.processingFormat,frameCapacity:AVAudioFrameCount(f.length)) else {throw AudioError.unsupported}
        try f.read(into:pcm)
        guard pcm.frameLength==f.length else {throw AudioError.unsupported}
        return pcm
    }
    init(_ pcm:AVAudioPCMBuffer,_ settings:Advanced) {
        let state=Stream(pcm,settings)
        stream=state
        let format=AVAudioFormat(standardFormatWithSampleRate:pcm.format.sampleRate,channels:2)!
        source=AVAudioSourceNode(format:format) { _,_,count,abl in
            state.fill(Int(count),UnsafeMutableAudioBufferListPointer(abl))
            return noErr
        }
        engine.attach(source)
        engine.connect(source,to:engine.mainMixerNode,format:format)
    }
    func update(_ settings:Advanced,_ dry:Bool,_ match:Bool) {
        let target=EQTarget(settings)
        stream.lock.withLock { $0.settings=target;$0.dry=dry;$0.match=match }
    }
    var time:Double {
        get {Double(stream.lock.withLock {$0.seek ?? $0.position})/stream.rate}
        set {
            let frame=min(Int(stream.audio.frameLength),max(0,Int(newValue*stream.rate)))
            stream.lock.withLock {$0.seek=frame}
        }
    }
    var finished:Bool {stream.lock.withLock {($0.seek ?? $0.position)>=Int(stream.audio.frameLength)}}
    func play() throws {if finished {time=0};try engine.start()}
    func pause() {engine.pause()}
    deinit {engine.stop()}
}
