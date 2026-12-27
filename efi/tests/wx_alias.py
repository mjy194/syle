#!/usr/bin/env python3
"""BSP physical-page W^X: supervisor writes via both aliases fault after seal."""
import os, re, subprocess, time
from pathlib import Path
from build_efi import build
root=Path(__file__).resolve().parents[1]
os.chdir(root)
out = build('efi_wx_alias')
for case in (1,2,3):
    esp = out / f'wx-{case}-esp'
    path = out / f'wx-{case}.log'
    env = dict(os.environ, ESP_DIR=str(esp), OVMF_VARS_RUNTIME=str(out / f'vars-wx-{case}.fd'))
    with path.open('w') as log:
        proc=subprocess.Popen(['scripts/run.sh'],env=env,stdout=log,stderr=subprocess.STDOUT)
        try:
            deadline=time.monotonic()+90
            while time.monotonic()<deadline:
                text=path.read_text(errors='replace')
                if 'PANIC.COMPLETE' in text: break
                if proc.poll() is not None: raise AssertionError(text)
                time.sleep(.1)
            else: raise AssertionError(text)
            assert 'RING3.ALL_CODE_ALIASES_RO' in text,text
            target=re.search(r'WX.ALIAS_WRITE_TEST address=0x([0-9a-f]+)',text)
            assert target,text
            assert 'vector=0x000000000000000e' in text,text
            assert 'error=0x0000000000000003' in text,text
            assert f'cr2=0x{int(target[1],16):016x}' in text.lower(),text
            assert 'WX ALIAS WRITE WAS ALLOWED' not in text,text
            stage='seal flush before any root switch' if case==3 else 'post-seal active user root'
            print(f'PASS W^X alias {case}: #PF error=3, exact CR2, {stage}')
        finally:
            proc.terminate()
            try: proc.wait(timeout=5)
            except subprocess.TimeoutExpired: proc.kill();proc.wait()
