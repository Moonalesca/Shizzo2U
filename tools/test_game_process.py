import shutil
import stat
import subprocess
import sys
import tempfile
import time
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import game_process


class GameRunningTest(unittest.TestCase):
    def test_detects_only_a_running_runner(self):
        for index in (0, -1):  # DOA2U's first runner and DOA1U's last
            with self.subTest(index=index):
                self.check_running_runner(index)

    def check_running_runner(self, index):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.assertFalse(game_process.game_running(root))
            runner = game_process.runner_paths(root)[index].resolve()
            runner.parent.mkdir(parents=True)
            if sys.platform == "win32":
                shutil.copy2(Path(shutil.which("ping")), runner)
                args = [str(runner), "-n", "30", "127.0.0.1"]
                runner.chmod(stat.S_IREAD)
            elif sys.platform.startswith("linux"):
                # A multicall coreutils binary dispatches by name and cannot be renamed to run sleep.
                shutil.copy2(sys.executable, runner)
                args = [str(runner), "-S", "-c", "import time; time.sleep(30)"]
            else:
                shutil.copy2(shutil.which("sleep"), runner)
                args = [str(runner), "30"]
            self.assertFalse(game_process.game_running(root))
            proc = subprocess.Popen(args, stdout=subprocess.DEVNULL)
            try:
                deadline = time.monotonic() + 5
                while not game_process.game_running(root) and time.monotonic() < deadline:
                    time.sleep(0.05)
                self.assertTrue(game_process.game_running(root))
                other = root / "other install"
                other_runner = game_process.runner_paths(other)[0]
                other_runner.parent.mkdir(parents=True)
                other_runner.touch()
                self.assertFalse(game_process.game_running(other))
            finally:
                proc.kill()
                proc.wait()
                if sys.platform == "win32":
                    runner.chmod(stat.S_IWRITE)
            self.assertFalse(game_process.game_running(root))

    def test_detects_only_this_installations_imports(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp).resolve()
            root, other = base / "my game (1)", base / "other"
            for script in (root / "tools/import_doa4_costumes.py", root / "tools/build_game.py",
                           root / "tools/run_game.py", other / "tools/import_doa4_costumes.py"):
                script.parent.mkdir(parents=True, exist_ok=True)
                script.write_text("import time; print(flush=True); time.sleep(30)\n", encoding="utf-8")
            for script, importing in ((root / "tools/import_doa4_costumes.py", True),
                                      ("tools/import_doa4_costumes.py", True),  # typed in the install's folder
                                      (root / "tools/build_game.py", True),
                                      (root / "tools/run_game.py", False),
                                      (other / "tools/import_doa4_costumes.py", False)):
                with self.subTest(script=script):
                    self.assertFalse(game_process.import_running(root))
                    with subprocess.Popen([sys.executable, "-u", str(script), "disc.iso"], cwd=root,
                                          stdout=subprocess.PIPE) as proc:
                        try:
                            proc.stdout.readline()
                            self.assertEqual(game_process.import_running(root), importing)
                        finally:
                            proc.kill()


if __name__ == "__main__":
    unittest.main()
