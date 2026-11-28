"""The source audit must not qualify a stale linked kernel after a rebuild."""
import unittest
from audit_personality import verify_build_collection
class BuildCollectionIdentity(unittest.TestCase):
 def setUp(self):
  self.kernel='31A69145-A775-39B5-A16A-83BA6012E4A0'
  self.build={'uuid_output':'UUID: '+self.kernel+' (arm64e) /tmp/kernel','kernel_sha256':'a'*64}
  self.collection={'kernel_uuid':self.kernel,'kernel_sha256':'a'*64}
 def test_matching_build(self):
  self.assertEqual(verify_build_collection(self.build,self.collection),(self.kernel,'a'*64))
 def test_stale_collection_after_rebuild(self):
  self.collection['kernel_uuid']='A72E176D-DE9A-3410-81B7-A5DDA68410FC'
  with self.assertRaisesRegex(ValueError,'does not match'):verify_build_collection(self.build,self.collection)
 def test_different_kernel_with_same_uuid(self):
  self.collection['kernel_sha256']='b'*64
  with self.assertRaisesRegex(ValueError,'does not match'):verify_build_collection(self.build,self.collection)
 def test_missing_or_ambiguous_compiled_uuid(self):
  for text in ['',self.build['uuid_output']+'\n'+self.build['uuid_output']]:
   with self.subTest(text=text),self.assertRaisesRegex(ValueError,'missing or ambiguous'):verify_build_collection({**self.build,'uuid_output':text},self.collection)
 def test_missing_or_invalid_digests(self):
  for value in ['',None,'a'*63,'g'*64]:
   with self.subTest(value=value),self.assertRaisesRegex(ValueError,'digest'):verify_build_collection({**self.build,'kernel_sha256':value},self.collection)
 def test_invalid_linked_uuid(self):
  with self.assertRaisesRegex(ValueError,'invalid'):verify_build_collection(self.build,{**self.collection,'kernel_uuid':'bad'})
if __name__=='__main__':unittest.main()
