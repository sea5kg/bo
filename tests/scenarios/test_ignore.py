from bo_scenario import Scenario, run_all


def test_ignore():
    with Scenario("ignore") as s:
        s.bo("ignore", "add", "*.log")
        s.bo("ignore", "add", "build/")
        s.project.write({"main.cpp": "int main() {}\n", "debug.log": "log\n", "build/a.o": "o\n"})

        s.bo("sync")
        assert s.server.read() == {"main.cpp": "int main() {}\n"}

        s.bo("ignore", "rm", "*.log")
        s.bo("sync")
        assert s.server.read() == {"main.cpp": "int main() {}\n", "debug.log": "log\n"}


def test_ignore_command():
    with Scenario("ignore-command") as s:
        s.bo("ignore", "add", "build/")
        assert "  1  build/" in s.bo("ignore", "ls").stdout

        assert s.bo("ignore", "add", ok=False).returncode == 3
        assert s.bo("ignore", "rm", "nothing", ok=False).returncode == 3


if __name__ == "__main__":
    run_all(globals())
