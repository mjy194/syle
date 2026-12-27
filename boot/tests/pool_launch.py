"""Check generated QEMU commands without starting a VM or copying images."""
import contextlib
import io
import json
from pathlib import Path
import runpy
import sys
import tempfile
from unittest.mock import patch

runner = Path(__file__).resolve().parents[2] / 'm2/run.py'


def defaults(expected, *options):
    with tempfile.TemporaryDirectory() as directory:
        builder = runner.with_name('build.py')
        build = Path(directory) / 'image'
        argv = [builder, build, 'efi', 'code', 'vars', *options]
        with patch.object(sys, 'argv', list(map(str, argv))), patch('shutil.copytree'), patch('subprocess.run'):
            runpy.run_path(str(builder), run_name='__main__')
        assert (build / 'domain-probe').is_file() == (expected is None)
        if expected is None:
            assert not (build / 'runtime-profile').exists()
            assert (build / 'host-cpus').read_text() == '2\n'
        else:
            assert (build / 'runtime-profile').read_text() == expected + '\n'


def launch(memory, multi=False, pool=None, windows=False, hosts=True, *, runtime=None,
           override=(), config=None, cpus=None, error='vm-pool', probe=False):
    with tempfile.TemporaryDirectory() as directory:
        build = Path(directory)
        out = build / 'run'
        for name in ('seed', 'disk'):
            with (build / name).open('wb') as image:
                image.truncate(67108864)
        if multi:
            (build / 'multi-vm').touch()
        if runtime is not None:
            (build / 'runtime-profile').write_text(runtime + '\n')
        if pool is not None:
            (build / 'vm-pool').write_text(pool + '\n')
        if windows:
            (build / 'windows-profile').write_text('4096\n')
        if probe:
            (build / 'domain-probe').touch()
            (build / 'host-cpus').write_text('2\n')
        elif hosts:
            (build / 'host-cpus').write_text('4\n' if pool is not None else '1\n')
        argv = [runner, build, out, '--seed', build / 'seed', '--disk', build / 'disk', '--vars', build / 'vars', *override]
        errors = io.StringIO()
        read_text = Path.read_text
        def read(path, *args, **kwargs):
            if path.name in ('physical_package_id', 'core_id'):
                return path.parents[1].name[3:]
            return read_text(path, *args, **kwargs)
        with patch.object(Path, 'read_text', read), patch('os.sched_getaffinity', return_value=range(4)), \
                patch.object(sys, 'argv', list(map(str, argv))), patch('os.umask') as umask, \
                patch('shutil.copyfile') as copy, patch('subprocess.Popen', side_effect=StopIteration) as spawn, \
                contextlib.redirect_stderr(errors):
            try:
                runpy.run_path(str(runner), run_name='__main__')
            except StopIteration:
                assert memory is not None
            except SystemExit as exc:
                assert memory is None and exc.code == 2 and error in errors.getvalue().splitlines()[-1], errors.getvalue()
                umask.assert_not_called()
                copy.assert_not_called()
                spawn.assert_not_called()
                assert not out.exists()
                return
        cmd = json.loads((out / 'command.json').read_text())
        assert cmd[cmd.index('-m') + 1] == memory
        if cpus is not None:
            assert cmd[cmd.index('-smp') + 1].startswith(f'{cpus},')
        cfg = out / 'esp/syle/runtime.cfg'
        assert (cfg.read_text() if cfg.is_file() else None) == config
        if runtime:
            multi = int((config or runtime).split()[0]) >= 2
        images = [call.args[1].name for call in copy.call_args_list if call.args[1].suffix == '.img']
        assert images == (['disk.img', 'disk2.img'] if multi else ['disk.img'])


launch('512M', hosts=False)
launch('1024M', True)
launch('1536M', True, '4 2 1')
launch('1536M', True, '2 2 0')
launch('6144M', True, '4 2 1', windows=True)
launch(None, False, '4 2 1')
launch(None, True, '4 2 1', hosts=False)
for invalid in ('', '4 2', '4 2 1 0', '4 x 1', '0 2 1', '2 0 1', '2 2 -1', '5 2 1'):
    launch(None, True, invalid)
single = '0 1 1 0 0'
pool = '3 4 2 2 1'
defaults(single)
defaults(None, '--domain-probe', '--nested')
launch('512M', probe=True, cpus=2)
launch('512M', probe=True, override=['--host-cpus', '2'], cpus=2)
for count in ('1', '3'):
    launch(None, probe=True, override=['--host-cpus', count], error='--host-cpus')
launch(None, probe=True, override=['--vm-pool', '1,0,0'])
launch(None, probe=True, runtime=single, error='domain-probe')
defaults('0 2 128 0 0', '--vcpus','128','--host-cpus','2')
defaults('1 4 1 0 0','--runtime-vcpus','--host-parallel')
defaults('2 1 1 1 0','--multi-vm')
defaults('3 1 1 1 1','--vm-pool','1,1,1','--host-cpus','1')
defaults(pool,'--vm-pool','2,2,1','--host-cpus','4')
launch('512M', runtime=single, cpus=1)
launch('512M', runtime=single, hosts=False, override=['--host-parallel'], config='0 2 1 0 0\n', cpus=2)
launch('1024M', runtime='2 1 1 1 0', cpus=1)
launch('1536M', runtime=pool, cpus=4)
launch('1536M', runtime=single, override=['--vm-pool','2,2,1'], config='3 2 2 2 1\n', cpus=2)
launch('1024M', runtime=pool, override=['--vm-pool','1,1,0','--host-cpus','1'], config='3 1 1 1 0\n', cpus=1)
launch('512M', True, '2 2 1', runtime=pool, override=['--vm-pool','8,0,0','--host-cpus','1'],
       config='0 1 8 0 0\n', cpus=1)
launch('512M', runtime='1 4 1 0 0', override=['--host-cpus','2'], config='1 2 1 0 0\n', cpus=2)
launch(None, runtime=pool, override=['--host-cpus','1'])
launch(None, override=['--vm-pool','1,1,1'])
for option in ('--check', '--no-serial'):
    launch(None, runtime=single, override=['--vm-pool', '1,1,0', option], error=option)
    launch(None, runtime='2 1 1 1 0', override=[option], error=option)
    launch(None, runtime=pool, override=[option], error=option)
    launch(None, multi=True, override=[option], error=option)
    launch(None, multi=True, pool='2 2 1', override=[option], error=option)
    launch('512M', multi=True, runtime=pool, override=['--vm-pool', '1,0,0', option], config='0 4 1 0 0\n')
launch('1536M', runtime=pool, override=['--socket'])
for invalid in ('1,0,1', '0,0,0', '2,5,0','1,1,-1','1,1','129,0,0'):
    launch(None, runtime=single, override=['--vm-pool',invalid])
print('Pool launch: memory, shared seed, optional C and invalid profiles PASS')
