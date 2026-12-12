#!/usr/bin/env python3
import sys
from pathlib import Path
import unittest
import copy
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools/mods'))
from validate_mod_catalog import validate
from renderer_benchmark import rank, backend_matches


class Features(unittest.TestCase):
    def test_catalog(self):
        entry = dict(id='example.tools', version='1.0', name='Tools', description='General tools',
                     api_revision=4, bytes=4096, sha256='a'*64,
                     url='https://github.com/example/tools/releases/download/v1.0/tools.zip')
        doc = {'schema': 1, 'mods': [entry]}
        self.assertEqual(validate(doc), 1)
        for key, value in [('url','https://github.com/example/tools/releases/latest/download/tools.zip'),
                           ('url','https://github.com/example/tools/releases/download/../tools.zip'),
                           ('url','https://github.com@other.com/example/tools/releases/download/v1/tools.zip'),
                           ('sha256','abc'), ('bytes',True), ('api_revision',0), ('id','../bad')]:
            bad = copy.deepcopy(doc); bad['mods'][0][key] = value
            with self.assertRaises(ValueError): validate(bad)
        with self.assertRaises(ValueError): validate({'schema':1,'mods':[entry,entry]})

    def test_ranking(self):
        def report(backend, low, p99, avg):
            return {'renderer':backend, 'slowest_1_percent_fps':low, 'frame_ms':{'p99':p99},
                    'average_fps':avg,'frames':1000}
        self.assertTrue(backend_matches('d3d12','Direct3D 12'))
        self.assertFalse(backend_matches('vulkan','OpenGL ES'))
        result = rank({'d3d12':[report('Direct3D 12',55,19,70)]*2,
                       'vulkan':[report('Vulkan',45,25,100)]*2,
                       'gles':[report('Vulkan',200,5,200)]*2,
                       'metal':[report('Metal',60,10,100)]}, 2)
        self.assertEqual([r['renderer'] for r in result], ['d3d12','vulkan'])


if __name__ == '__main__': unittest.main()
