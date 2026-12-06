"""Installer selection tests: restart, interruption, trial failure and data safety."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from selection import Selection

class SelectionTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.base=Path(self.temp.name)
        self.home=self.base/'home';self.home.mkdir();(self.home/'notes').write_text('keep my files')
        self.path=self.base/'catalog';self.catalog=Selection.create(self.path,'a'*64)
    def tearDown(self):self.temp.cleanup()
    def stage(self,name,digest='b'*64,complete=True):
        root=self.path/'roots'/name;root.mkdir()
        (root/'deployment.json').write_text(json.dumps(dict(generation=name,archive_sha256=digest,role='system',setup_complete=complete)))
    def confirm(self,name):
        self.catalog.schedule(name);trial=self.catalog.begin_boot();self.catalog.confirm_boot(trial['token'],name)
    def test_install_reinstall_and_rollback_preserve_home(self):
        self.stage('first');self.confirm('first')
        self.stage('second','c'*64);self.catalog.schedule('second')
        self.assertEqual(self.catalog.status()['active'],'first')
        trial=Selection(self.path).begin_boot();self.catalog.confirm_boot(trial['token'],'second')
        self.assertEqual(self.catalog.status()['previous'],'first')
        self.catalog.rollback();self.assertEqual(Selection(self.path).begin_boot()['generation'],'first')
        self.assertEqual((self.home/'notes').read_text(),'keep my files')
        self.assertTrue((self.path/'roots/second/deployment.json').exists())
    def test_failed_first_boot_returns_to_recovery(self):
        self.stage('first');self.catalog.schedule('first');self.catalog.begin_boot()
        self.assertEqual(Selection(self.path).begin_boot()['mode'],'recovery')
        self.assertEqual(self.catalog.status()['last_failure']['generation'],'first')
    def test_failed_reinstall_uses_last_confirmed_root(self):
        self.stage('first');self.confirm('first');self.stage('second');self.catalog.schedule('second')
        trial=self.catalog.begin_boot();self.assertEqual(trial['generation'],'second')
        fallback=Selection(self.path).begin_boot();self.assertEqual(fallback['generation'],'first')
        with self.assertRaises(ValueError):self.catalog.confirm_boot(trial['token'],'second')
    def test_cancel_and_incomplete_setup_do_not_activate(self):
        self.stage('incomplete',complete=False)
        with self.assertRaises(ValueError):self.catalog.schedule('incomplete')
        self.stage('ready');self.catalog.schedule('ready');self.catalog.cancel()
        self.assertEqual(self.catalog.begin_boot()['mode'],'recovery')
    def test_interrupted_publish_retains_previous_state(self):
        self.stage('first');self.confirm('first');self.stage('second')
        before=(self.path/'selection.json').read_bytes()
        with patch('selection.os.replace',side_effect=OSError('simulated power loss')):
            with self.assertRaises(OSError):self.catalog.schedule('second')
        self.assertEqual((self.path/'selection.json').read_bytes(),before)
        self.assertEqual(Selection(self.path).begin_boot()['generation'],'first')
    def test_incorrect_confirmation_and_changed_receipt_are_rejected(self):
        self.stage('first');self.catalog.schedule('first');trial=self.catalog.begin_boot()
        with self.assertRaises(ValueError):self.catalog.confirm_boot('bad-token','first')
        receipt=self.path/'roots/first/deployment.json';data=json.loads(receipt.read_text());data['archive_sha256']='c'*64;receipt.write_text(json.dumps(data))
        with self.assertRaises(ValueError):self.catalog.confirm_boot(trial['token'],'first')
    def test_unknown_targets_and_pending_replacement_are_rejected(self):
        with self.assertRaises(FileExistsError):Selection.create(self.path,'a'*64)
        with self.assertRaises(ValueError):self.catalog.schedule('../outside')
        self.stage('first');self.stage('second');self.catalog.schedule('first')
        with self.assertRaises(ValueError):self.catalog.schedule('second')

if __name__=='__main__':unittest.main()
