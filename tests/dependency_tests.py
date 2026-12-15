"""Vérifie les frontières entre les modules du cœur sans compiler le moteur."""

from graphlib import TopologicalSorter
from pathlib import Path
import re
import unittest


CORE = Path(__file__).resolve().parents[1] / "core"
INCLUDE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.MULTILINE)


class DependencyTests(unittest.TestCase):
    def test_local_includes(self):
        graph = {}
        for path in CORE.rglob("*"):
            if path.suffix not in {".cpp", ".h", ".hpp", ".inc", ".inl"}:
                continue
            name = path.relative_to(CORE).as_posix()
            graph[name] = set()
            source = path.read_text(encoding="utf-8-sig")
            self.assertNotRegex(source, r'(?m)^\s*#\s*include\s*<(?:.*/)?engine_state\.h>', name)
            for include in INCLUDE.findall(source):
                if include == "shared_core_build_generated.h":
                    continue
                target = path.parent / include
                if not target.is_file():
                    target = CORE / include
                self.assertTrue(target.is_file(), f"{name} inclut un fichier absent ({include})")
                self.assertTrue(target.resolve().is_relative_to(CORE), f"{name} sort du cœur ({include})")
                graph[name].add(target.resolve().relative_to(CORE).as_posix())

        # A cycle fails with the complete chain of headers in CycleError.
        dependencies = {}
        for name in TopologicalSorter(graph).static_order():
            direct = graph[name]
            dependencies[name] = direct.union(*(dependencies[item] for item in direct))
        for name, headers in dependencies.items():
            self.assertNotIn("engine_state.h", headers, f"{name} dépend de l’état global du moteur")
            if name.startswith("audio/") or name == "runtime/view_diagnostics.cpp":
                presentation = {item for item in headers if item.startswith("presentation/")}
                self.assertFalse(presentation - {"presentation/view_api.h", "presentation/window_visibility.h"}, name)
        self.assertEqual(dependencies["presentation/window_placement.h"],
                         {"windows_api.h", "presentation/window_geometry.h"})
        self.assertEqual(dependencies["presentation/window_geometry.h"], set())
        for name in ("presentation/window_reveal.h",
                     "presentation/renderers/gdi_presenter.h", "presentation/renderers/dib_buffers.h"):
            self.assertFalse(dependencies[name] - {"windows_api.h", "session_slots.h"}, name)
        for name in ("runtime/performance_metrics.h", "runtime/frame_diagnostics.h", "runtime/journal.h",
                     "runtime/retention.h", "runtime/stall_sampler.h", "presentation/view_api.h",
                     "presentation/frame_sample.h", "presentation/frame_rate_policy.h",
                     "presentation/presentation_extent.h", "presentation/renderers/d3d12_completion.h",
                     "presentation/window_occlusion.h", "presentation/window_visibility.h",
                     "presentation/frame_presentation.h", "sessions/session_cleanup_policy.h",
                     "world/deferred_cleanup.h", "world/scene_layers.h", "world/urp_camera_fields.h",
                     "world/animator_pool.h"):
            self.assertFalse(dependencies[name], name)
        for name in ("presentation/render_target.h", "presentation/view_composition.h", "presentation/view_target.h"):
            self.assertFalse(dependencies[name] - {"presentation/presentation_extent.h"}, name)
        allowed = {"presentation/view_target.h", "presentation/view_api.h", "presentation/presentation_extent.h",
                   "runtime/journal.h", "session_slots.h"}
        self.assertFalse(dependencies["presentation/view_target.cpp"] - allowed)


if __name__ == "__main__":
    unittest.main()
