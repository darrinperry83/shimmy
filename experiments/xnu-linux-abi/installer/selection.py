"""Durable root selection for the future native installer/boot launcher.

This controls selection only. Root extraction, user setup, native boot and health
attestation are separate integrations; no operation here installs a kernel.
"""
from contextlib import contextmanager
import fcntl
import json
import os
from pathlib import Path
import re
import secrets
import tempfile

GENERATION=re.compile(r'[a-z0-9][a-z0-9-]{0,63}\Z')
DIGEST=re.compile(r'[0-9a-f]{64}\Z')

class Selection:
    def __init__(self,path):
        self.path=Path(path)

    @classmethod
    def create(cls,path,recovery_sha256):
        if not DIGEST.fullmatch(recovery_sha256):raise ValueError('invalid recovery digest')
        obj=cls(path)
        # Require a new, dedicated metadata directory. Never adopt a live root.
        obj.path.mkdir(mode=0o700,parents=False,exist_ok=False)
        (obj.path/'roots').mkdir(mode=0o700)
        obj._write(dict(schema=1,recovery_sha256=recovery_sha256,active=None,
                        previous=None,pending=None,trial=None,last_failure=None))
        return obj

    @contextmanager
    def _locked(self):
        if self.path.is_symlink() or not self.path.is_dir():raise ValueError('invalid selection directory')
        with (self.path/'lock').open('a+b') as lock:
            fcntl.flock(lock,fcntl.LOCK_EX)
            state=json.loads((self.path/'selection.json').read_text())
            if state.get('schema')!=1:raise ValueError('unsupported selection schema')
            try:yield state
            finally:fcntl.flock(lock,fcntl.LOCK_UN)

    def _write(self,state):
        fd,name=tempfile.mkstemp(prefix='.selection-',dir=self.path)
        try:
            with os.fdopen(fd,'w') as f:
                json.dump(state,f,sort_keys=True);f.write('\n');f.flush();os.fsync(f.fileno())
            os.replace(name,self.path/'selection.json')
            directory=os.open(self.path,os.O_RDONLY)
            try:os.fsync(directory)
            finally:os.close(directory)
        finally:
            if os.path.exists(name):os.unlink(name)

    def _receipt(self,generation):
        if not isinstance(generation,str) or not GENERATION.fullmatch(generation):raise ValueError('invalid generation')
        root=self.path/'roots'/generation
        if root.is_symlink() or not root.is_dir():raise ValueError('staged root missing')
        receipt=json.loads((root/'deployment.json').read_text())
        if receipt.get('generation')!=generation or receipt.get('role')!='system' or receipt.get('setup_complete') is not True:
            raise ValueError('system setup is incomplete')
        if not isinstance(receipt.get('archive_sha256'),str) or not DIGEST.fullmatch(receipt['archive_sha256']):
            raise ValueError('root archive identity missing')
        return receipt

    def status(self):
        with self._locked() as state:return dict(state)

    def schedule(self,generation):
        """Publish an already deployed, verified and configured system root."""
        with self._locked() as state:
            self._receipt(generation)
            if state['pending'] or state['trial']:raise ValueError('another install is pending')
            if generation in (state['active'],state['previous']):raise ValueError('root is already retained')
            state['pending']=generation;self._write(state)

    def begin_boot(self):
        """Select a root; an unconfirmed previous attempt falls back once."""
        with self._locked() as state:
            if state['trial']:
                state['last_failure']=dict(generation=state['trial']['generation'],reason='boot-not-confirmed')
                state['pending']=None;state['trial']=None;self._write(state)
                return self._choice(state['active'],None)
            if state['pending']:
                generation=state['pending'];receipt=self._receipt(generation)
                token=secrets.token_hex(32)
                state['trial']=dict(generation=generation,token=token,archive_sha256=receipt['archive_sha256'])
                self._write(state);return self._choice(generation,token)
            return self._choice(state['active'],None)

    def _choice(self,generation,token):
        if generation is None:return dict(mode='recovery',generation=None,token=None)
        self._receipt(generation)
        return dict(mode='system',generation=generation,token=token)

    def confirm_boot(self,token,generation):
        """Native health provider must authenticate the running domain first."""
        with self._locked() as state:
            trial=state['trial']
            if not trial or trial['generation']!=generation or not secrets.compare_digest(trial['token'],token):
                raise ValueError('stale or incorrect boot confirmation')
            receipt=self._receipt(generation)
            if receipt['archive_sha256']!=trial['archive_sha256']:raise ValueError('trial root identity changed')
            state['previous']=state['active'];state['active']=generation
            state['pending']=None;state['trial']=None;self._write(state)

    def cancel(self):
        with self._locked() as state:
            if state['trial']:raise ValueError('cannot cancel a boot in progress')
            state['pending']=None;self._write(state)

    def rollback(self):
        with self._locked() as state:
            if state['pending'] or state['trial']:raise ValueError('resolve pending boot first')
            if not state['previous']:raise ValueError('no previous system root')
            self._receipt(state['previous'])
            state['active'],state['previous']=state['previous'],state['active'];self._write(state)
