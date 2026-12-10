from bo_scenario import Scenario, run_all


def test_sync():
    with Scenario("sync") as s:
        s.project.write({"hello.txt": "hello\n", "src/main.cpp": "int main() {}\n"})

        sent = s.bo("sync")
        assert "SEND FILE hello.txt" in sent.stdout
        assert s.server.read() == {"hello.txt": "hello\n", "src/main.cpp": "int main() {}\n"}

        s.project.write({"hello.txt": "hello again\n", "readme.md": "# bo\n"})
        s.project.remove("src/main.cpp")

        synced = s.bo("sync")
        assert "DELETED src/main.cpp" in synced.stdout
        assert s.server.read() == {"hello.txt": "hello again\n", "readme.md": "# bo\n"}


def test_sync_of_one_directory():
    with Scenario("sync-dir") as s:
        s.project.write({"src/main.cpp": "one\n", "docs/readme.md": "one\n"})

        s.bo("sync", "src")
        assert s.server.read() == {"src/main.cpp": "one\n"}

        s.bo("sync")
        assert s.server.read() == {"src/main.cpp": "one\n", "docs/readme.md": "one\n"}


def test_broken_cache():
    with Scenario("broken-cache") as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")

        (s.home / "cache.sqlite").write_text("this is not a database")

        refused = s.bo("sync", input="n\n", ok=False)
        assert "ERROR (601)" in refused.stderr
        assert "SEND FILE hello.txt" in s.bo("sync", input="y\n").stdout


if __name__ == "__main__":
    run_all(globals())
