"""Prepare the pinned CC BY-SA 4.0 Apollo checkpoint. See NOTICE.txt."""
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

URL = "https://huggingface.co/JusperLee/Apollo/resolve/main/pytorch_model.bin"
SHA = "99d9af7f1ff20e63c393035513a655392818d66b4d7fc23d658175c1f15e8d76"
root = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(dir=root) as folder:
    tmp = Path(folder)
    if len(sys.argv) > 1:
        source = Path(sys.argv[1])
    else:
        source = tmp / "apollo.bin"
        subprocess.run(["curl", "-fL", "--retry", "2", URL, "-o", str(source)], check=True)
    if hashlib.sha256(source.read_bytes()).hexdigest() != SHA:
        raise SystemExit("Unexpected Apollo checkpoint SHA-256. See NOTICE.txt.")
    # This exact checkpoint stores the OrderedDict before the training-only
    # OmegaConf object. End the outer dict there, without deserializing pickle.
    weights = tmp / "weights.pt"
    with zipfile.ZipFile(source) as src, zipfile.ZipFile(weights,"w") as dst:
        for name in src.namelist():
            data = src.read(name)
            if name.endswith("/data.pkl"):
                prefix, marker, _ = data.partition(b'X\n\x00\x00\x00model_args')
                if not marker or len(prefix)!=97512:
                    raise SystemExit("Unexpected model metadata")
                data=prefix+b'u.'
            dst.writestr(name,data)
    weights.replace(root / "weights.pt")
print("Apollo weights ready. Run bash build.sh.")
