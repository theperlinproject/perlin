import sys
import re
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import java_to_slang as converter
import slang_rewrite as rewrite


class ConversionTests(unittest.TestCase):
    def test_uniform_dependent_globals_run_after_uniform_feed(self):
        source = "static vec2 view = vec2(viewWidth, viewHeight);\nvoid stageMain() {\n}"
        result = rewrite._defer_global_initializers(source)
        self.assertIn("static vec2 view;", result)
        self.assertGreater(result.index("view = vec2"), result.index("void stageMain"))

    def test_multiline_function_parameters_are_not_globals(self):
        source = "// comment (\nvoid helper(vec3 a,\nvec3 b) {\n}\nvec3 color = vec3(1.0);"
        result = rewrite._slang_globals(source)
        self.assertIn("\nvec3 b)", result)
        self.assertIn("static vec3 color", result)

    def test_emission_uses_one_buffer_and_real_matrix_product(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            world = root / "shaders/world0"
            world.mkdir(parents=True)
            (world / "probe.vsh").write_text(
                "uniform mat4 first;\nuniform mat4 second;\n"
                "varying vec2 uv;\nvoid main() {\n"
                "gl_Position = first * second * gl_Vertex;\nuv = first[1].xy;\n}\n"
            )
            (world / "probe.fsh").write_text(
                "varying vec2 uv;\nuniform float viewWidth;\n"
                "vec2 size = vec2(viewWidth);\nvoid main() {\ngl_FragData[0] = vec4(uv / size, 0.0, 1.0);\n}\n"
            )
            output = root / "probe.slang"
            converter.emit_program(root, "probe", "world0", output, fullscreen=True)
            text = output.read_text()
            self.assertNotIn("cbuffer JavaUniforms", text)
            self.assertIn("#define PERLIN_JAVA_UNIFORMS", text)
            self.assertIn("mul(first, second)", text)
            self.assertIn("transpose(first)[1]", text)
            self.assertIn("output.clipPosition = float4(input.a_position.xy, 0.0, 1.0)", text)
            self.assertLess(
                text.index("fs_stage::viewWidth = u_jviewWidth"), text.index("fs_stage::stageMain();")
            )

    def test_boolean_uniforms_use_integer_transport(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            world = root / "shaders/world0"
            world.mkdir(parents=True)
            flags = (
                "uniform bool heavyFog;\n"
                "uniform bool isElytraFlying;\n"
                "uniform bvec3 flags;\n"
                "uniform bool toggles[2];\n"
            )
            (world / "probe.vsh").write_text(flags + "void main() {\ngl_Position = gl_Vertex;\n}\n")
            (world / "probe.fsh").write_text(
                flags + "void main() {\ngl_FragData[0] = vec4(heavyFog ? 1.0 : 0.0);\n}\n"
            )
            output = root / "probe.slang"
            converter.emit_program(root, "probe", "world0", output, fullscreen=True)
            text = output.read_text()
            uniforms = text.split("#define PERLIN_JAVA_UNIFORMS", 1)[1].split('#include "vv_resources.slang"', 1)[
                0
            ]
            self.assertNotRegex(uniforms, r"\b(?:bool[234]?|bvec[234])\b")
            for name in ("heavyFog", "isElytraFlying"):
                self.assertIn(f"int u_j{name};", uniforms)
                self.assertEqual(text.count(f"static bool {name};"), 2)
                for stage in ("vs_stage", "fs_stage"):
                    self.assertIn(f"{stage}::{name} = (u_j{name} != 0);", text)
            self.assertIn("typealias bvec3 = bool3;", text)
            self.assertIn("int3 u_jflags;", uniforms)
            self.assertIn("int u_jtoggles[2];", uniforms)
            self.assertEqual(text.count("static bool3 flags;"), 2)
            self.assertEqual(text.count("static bool toggles[2];"), 2)
            for stage in ("vs_stage", "fs_stage"):
                self.assertIn(f"{stage}::flags = (u_jflags != int3(0));", text)
                self.assertIn(f"{stage}::toggles[i] = (u_jtoggles[i] != 0);", text)

    def test_checked_in_java_uniform_blocks_are_host_shareable(self):
        paths = sorted((ROOT / "src/shaders/slang/programs").glob("java_*.slang"))
        self.assertTrue(paths, "Missing bundled Java shaders")
        seen = set()
        for path in paths:
            with self.subTest(program=path.stem):
                text = path.read_text()
                if "#define PERLIN_JAVA_UNIFORMS" not in text:
                    continue
                uniforms = text.split("#define PERLIN_JAVA_UNIFORMS", 1)[1].split(
                    '#include "vv_resources.slang"', 1
                )[0]
                self.assertNotRegex(uniforms, r"\b(?:bool[234]?|bvec[234])\b")
                for name in ("heavyFog", "isElytraFlying"):
                    if f"u_j{name};" not in uniforms:
                        continue
                    seen.add(name)
                    self.assertIn(f"int u_j{name};", uniforms)
                    self.assertEqual(text.count(f"static bool {name};"), 2)
                    for stage in ("vs_stage", "fs_stage"):
                        self.assertIn(f"{stage}::{name} = (u_j{name} != 0);", text)
        self.assertEqual(seen, {"heavyFog", "isElytraFlying"})

    def test_shared_uniform_blocks_do_not_contain_booleans(self):
        for path in (ROOT / "src/shaders/slang").rglob("*.slang"):
            text = path.read_text()
            for block in re.findall(r"^\s*UNIFORMS_BEGIN\b(.*?)^\s*UNIFORMS_END\b", text, re.M | re.S):
                with self.subTest(path=str(path.relative_to(ROOT))):
                    self.assertNotRegex(block, r"\b(?:bool[234]?|bvec[234])\s+\w+")


if __name__ == "__main__":
    unittest.main()
