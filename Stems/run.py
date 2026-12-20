"""Estimate the backing on 44.1 kHz stereo float32 PCM, using a local UVR installation."""
from pathlib import Path
import os, sys, hashlib
os.environ["OMP_NUM_THREADS"] = "1"
os.environ["VECLIB_MAXIMUM_THREADS"] = "1"
sys.path.insert(0,str(Path.home()/"Library/Application Support/Clearwave/stems-ort"))
import numpy as np
import onnxruntime as ort

# Parameters from UVR's model_data.json entry 55657dd70583b0fedfba5f67df11d711.
FFT, HOP, FRAMES = 6144, 1024, 256
COUNT = HOP*(FRAMES-1)
EDGE, OVERLAP = HOP*6, HOP*14
BLOCK = COUNT-EDGE*2
WIN = np.hanning(FFT+1)[:-1].astype(np.float32)
RAMP = np.sin(np.linspace(0,np.pi/2,OVERLAP,dtype=np.float32))[:,None]**2
WEIGHT = np.zeros((COUNT+FFT,),dtype=np.float32)
for t in range(FRAMES):
    WEIGHT[t*HOP:t*HOP+FFT] += WIN**2

def estimate(session, pcm):
    # input [samples,2] -> [1, Lre/Lim/Rre/Rim, frequency, frame]
    frames = np.lib.stride_tricks.sliding_window_view(
        np.pad(pcm,((FFT//2,FFT//2),(0,0)),mode="reflect"), FFT,axis=0)[::HOP]
    freq = np.fft.rfft(frames*WIN,axis=-1).transpose(1,2,0)[:,:-1,:]
    channels = np.stack((freq.real,freq.imag),axis=1).reshape(1,4,FFT//2,FRAMES)
    channels[:,:,:3,:] = 0
    y = session.run(None,{session.get_inputs()[0].name:np.ascontiguousarray(channels,dtype=np.float32)})[0][0]
    z = (y[0::2]+1j*y[1::2]).transpose(2,0,1)
    chunks = np.fft.irfft(z,n=FFT,axis=2)*WIN
    wave = np.zeros((2,COUNT+FFT),dtype=np.float32)
    for i in range(FRAMES):
        wave[:,i*HOP:i*HOP+FFT] += chunks[i]
    margin = FFT//2+EDGE
    return (wave[:,margin:-margin]/WEIGHT[margin:-margin]).T*1.022

def run(model,src,dst):
    with open(model,"rb") as f:
        signature = hashlib.file_digest(f,"sha256").hexdigest()
    if signature!="317554b07fe1ea5279a77f2b1520a41ea4b93432560c4ffd08792c30fddf9adc":
        raise RuntimeError("Эта версия Inst HQ 3 не проверена. Импортируйте готовые дорожки.")
    opts = ort.SessionOptions()
    opts.intra_op_num_threads = 2
    opts.inter_op_num_threads = 1
    opts.enable_cpu_mem_arena=False
    opts.enable_mem_pattern=False
    opts.add_session_config_entry("session.intra_op.allow_spinning","0")
    sess=ort.InferenceSession(str(model),sess_options=opts,providers=["CPUExecutionProvider"])
    x=np.memmap(src,dtype="<f4",mode="r").reshape(-1,2)
    if not len(x): raise ValueError("Пустая запись")
    tail=None
    with open(dst,"wb") as target:
        for i in range(0,len(x),BLOCK-OVERLAP):
            if os.getppid()==1: raise RuntimeError("Приложение закрыто")
            start=i-EDGE
            segment=x[max(0,start):start+COUNT]
            left=max(0,-start)
            padded=np.pad(segment,((left,COUNT-left-len(segment)),(0,0)))
            out=estimate(sess,padded)[:min(BLOCK,len(x)-i)]
            if not np.isfinite(out).all() or abs(out).max()>10:
                raise RuntimeError("Не удалось восстановить инструментал")
            if tail is not None: out[:OVERLAP]=tail*(1-RAMP)+out[:OVERLAP]*RAMP
            end=i+len(out)==len(x)
            (out if end else out[:-OVERLAP]).astype('<f4',copy=False).tofile(target)
            print((i+len(out))/len(x),flush=True)
            if end: break
            tail=out[-OVERLAP:].copy()

if __name__=="__main__":
    run(*sys.argv[1:])
