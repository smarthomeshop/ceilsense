"""Compile the production component against a deterministic local SCD41 fixture."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
DRIVER = ROOT / "components/shs_scd41"


class SCD41Tests(unittest.TestCase):
    def test_driver(self):
        with tempfile.TemporaryDirectory() as work:
            for file in DRIVER.glob("shs_scd41.*"):
                for path in re.findall(r'#include "(esphome/[^"]+)"', file.read_text()):
                    stub = Path(work) / path
                    stub.parent.mkdir(exist_ok=True, parents=True)
                    stub.write_text('#include "scd41_fixture.h"\n')
            binary = Path(work) / "check"
            subprocess.run(
                ["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
                 "-I", work, "-I", str(ROOT / "tests"), "-I", str(DRIVER),
                 str(ROOT / "tests/scd41_test.cpp"), str(DRIVER / "shs_scd41.cpp"),
                 "-o", str(binary)], check=True,
            )
            subprocess.run([str(binary)], check=True, timeout=10)

    def test_offset_word_limits(self):
        import runpy
        from esphome import config_validation as cv

        validate = runpy.run_path(str(DRIVER / "sensor.py"))["OFFSET_SCHEMA"]
        maximum = 175 * 65535 / 65536
        for offset in (0, 10, 13.8, 17, maximum):
            self.assertEqual(validate(offset), offset)
        for offset in (-0.001, maximum + 0.000001, 175, float("nan"), float("inf")):
            with self.assertRaises(cv.Invalid):
                validate(offset)

    def test_control_defaults(self):
        controls = (DRIVER / "controls.yaml").read_text()
        self.assertIn("id: co2_asc_switch", controls)
        self.assertEqual(controls.count("restore_value: true"), 2)
        for key, maximum in [("co2_asc_target", 600), ("co2_calibration_reference", 2000)]:
            block = controls.split("id: " + key + "\n")[1].split("  - platform:")[0]
            self.assertIn("min_value: 400", block)
            self.assertIn("max_value: " + str(maximum), block)
            self.assertIn("step: 1\n", block)
        self.assertIn("initial_value: 400", controls)
        text = (ROOT / "ceilsense-v1/packages/scd4x.yaml").read_text()
        self.assertIn("initial_reference: 426", text)
        self.assertEqual(text.count(".calibrate();"), 1)
        self.assertEqual(text.count("platform: shs_scd41"), 1)
        self.assertIn("id: scd4x_calibrate_426", text)
        self.assertNotIn("scd4x.perform_forced_calibration", text)
        self.assertIn("ambient_pressure_compensation_source: bmp_pressure", text)
        self.assertIn("RESTORE_DEFAULT_OFF", text)
        self.assertIn("timeout: 90s", text)
        self.assertNotIn("reboot", (DRIVER / "shs_scd41.cpp").read_text())

    def test_factory_initialization_window(self):
        packages = ROOT / "ceilsense-v1/packages"
        sensor = (packages / "factory_hardware_test_complete.yaml").read_text()
        overall = (packages / "factory_hardware_test.yaml").read_text()
        self.assertIn("wait_until:", sensor)
        self.assertIn("timeout: 10s", sensor)
        self.assertEqual(sensor.count("id(scd41_sensor).measurement_started()"), 2)
        self.assertNotIn("delay: 3s", sensor)
        self.assertIn("timeout: 22s", overall)
        self.assertIn("SHS_TEST/1", sensor)

    def test_sensor_is_optional(self):
        for src in (ROOT / "ceilsense-v1").glob("ceilsense-basic-*.yaml"):
            text = src.read_text()
            self.assertNotIn("shs_scd41", text)
            self.assertNotIn("!include packages/scd4x.yaml", text)


if __name__ == "__main__":
    unittest.main()
