"""Build the patched raw image. Package it with ./flash-firmware.py pack. This script never flashes.

  build.py [Q6nanoB | Q6nano]
"""
from pathlib import Path
from hashlib import sha256
from tempfile import TemporaryDirectory
import importlib.util
import subprocess
import sys
from targets import TARGETS, Q6NANOB

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]

def package(name):
    path = ROOT / "firmware" / name
    if not path.exists():
        sys.exit(f"Missing {path}. Get it as described in q6/extension/README.md.")
    spec = importlib.util.spec_from_file_location("flash_firmware", ROOT / "flash-firmware.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.Package(path.read_bytes()).plain

def stock(target=Q6NANOB):
    return package(target.stock)

def patched(target=Q6NANOB):
    """The last local build, or else the released package."""
    out = HERE / target.lab
    return out.read_bytes() if out.exists() else package(target.released)

def build(target=Q6NANOB):
    raw = bytearray(stock(target))
    if sha256(raw).hexdigest() != target.digest or len(raw) != target.end-target.base:
        raise ValueError("Wrong firmware image")
    names = [f"-DFN_{k}={v:#x}" for k,v in target.code.items()] + [f"-DAT_{k}={v:#x}" for k,v in target.data.items()]
    places = [f"-Wl,--defsym=SITE_{k}={addr:#x}" for k,(addr,_) in target.sites.items()]
    with TemporaryDirectory() as work:
        elf = Path(work)/"patch.elf"
        subprocess.run(["arm-none-eabi-gcc","-mcpu="+target.cpu,"-mthumb","-Os","-Wall","-Werror",
                        "-ffreestanding","-fno-builtin","-fno-pie","-nostdlib",*names,*places,
                        f"-Wl,--defsym=EXTENSION={target.end:#x}","-T","layout.ld",
                        "hooks.S","remote.c","-o",elf],cwd=HERE,check=True)
        def section(name):
            dest = Path(work)/name
            subprocess.run(["arm-none-eabi-objcopy","-O","binary","-j","."+name,elf,dest],check=True)
            return dest.read_bytes()
        for name,(addr,before) in target.sites.items():
            pos = addr-target.base
            branch = section(name)
            if raw[pos:pos+4] != bytes.fromhex(before) or len(branch)!=4:
                raise ValueError(f"Unexpected {name} site")
            raw[pos:pos+4] = branch
        raw.extend(section("extension"))
        raw.extend(b"\xff"*(-len(raw)%256))
    if target.base+len(raw) > target.limit:
        raise ValueError("The image does not fit the application region")
    return bytes(raw)

if __name__ == "__main__":
    target = TARGETS[sys.argv[1]] if len(sys.argv) > 1 else Q6NANOB
    image = build(target)
    (HERE/target.lab).write_bytes(image)
    print(target.lab, len(image), sha256(image).hexdigest())
