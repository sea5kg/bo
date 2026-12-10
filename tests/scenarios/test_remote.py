import time

from bo_scenario import Scenario, run_all


def test_remote_ls():
    with Scenario("remote-ls") as s:
        s.project.write({"src/main.cpp": "int main() {}\n"})
        s.bo("sync")

        assert "src/" in s.bo("remote", "ls").stdout
        assert "main.cpp" in s.bo("remote", "ls", "-R").stdout


def test_remote_run():
    with Scenario("remote-run") as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")

        assert "hello.txt" in s.bo("remote", "run", "ls").stdout


def test_remote_run_in_background():
    with Scenario("remote-background") as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")

        started = s.bo("remote", "run", "-b", "sleep 1; echo done > result.txt")
        assert "Started on the server: pid" in started.stdout
        assert not (s.server.path / "result.txt").exists()

        s.bo("remote", "run", "-b", "-o", "build.log", "echo built")
        time.sleep(3)
        assert (s.server.path / "result.txt").read_text() == "done\n"
        assert (s.server.path / "build.log").read_text() == "built\n"


def test_diff():
    with Scenario("diff") as s:
        s.project.write({"hello.txt": "hello\n"})

        assert "new:" in s.bo("diff", ok=False).stdout

        s.bo("sync")
        assert "Nothing to synchronize" in s.bo("diff").stdout


if __name__ == "__main__":
    run_all(globals())
