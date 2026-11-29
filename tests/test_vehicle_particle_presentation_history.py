from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import vehicle_particle_presentation_history as history


def word(value):
    return struct.pack("<f", value)[::-1].hex()


def frame(x):
    return [1, 0, 0, 0, 1, 0, 0, 0, 1, x, 0, 0]


def paint(ordinal, clock, blend):
    return (f"FV_PARTICLE_PRESENTATION {ordinal} {clock} {clock} 2610 4294967295 " +
            word(blend) + " " + " ".join(map(word, frame(0) + frame(1))))


def window(ordinal, blend):
    return (f"FV_PARTICLE_SOURCE_WINDOW {ordinal} {word(blend)} " +
            " ".join(map(word, frame(1) + frame(2) + frame(1 + blend))))


class PresentationHistoryTests(unittest.TestCase):
    def test_manager_ordinals_survive_shared_publications(self):
        native = dict(frames=[dict(race_time_ms=30, input_load_race_time_ms=-2600,
                simulation_telemetry=dict(start=dict(position=[0, 0, 0])),
                dyna_history_telemetry=[dict(race_time_ms=t, position=[x, 0, 0])
                                        for t, x in [(10, 0), (20, 1), (30, 2)]])])
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "native.log"
            log.write_text("\n".join([paint(0, 2619, .9), window(0, .9),
                                       paint(1, 2620, 1), window(1, 0)]))
            samples = history.export(native, log, 30, 20)
        self.assertEqual([s["manager"] for s in samples], [19, 20])
        self.assertEqual([s["publish"] for s in samples], [20, 20])
        self.assertEqual(samples[1]["state_blend"], 1)
        self.assertEqual(samples[1]["source_blend"], 0)
        self.assertEqual(samples[0]["source_from"], 10)

    def test_truncated_or_unbound_windows_fail_closed(self):
        for rows in ([paint(1, 2619, .9)], [paint(0, 2619, .9)[:-9]],
                     [window(0, .9)], [paint(0, 2619, .9), window(0, .9), window(0, .9)]):
            with tempfile.TemporaryDirectory() as directory:
                log = Path(directory) / "native.log"
                log.write_text("\n".join(rows))
                with self.assertRaises(ValueError):
                    history.read_presentations(log)


if __name__ == "__main__":
    unittest.main()
