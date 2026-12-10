from bo_scenario import Scenario, run_all


def test_sync_back():
    with Scenario("sync-back") as s:
        s.project.write({"main.cpp": "int main() {}\n"})
        s.bo("sync")

        s.server.write({"main.cpp": "int main() { return 0; }\n", "result.txt": "made on the server\n"})

        s.bo("sync", "back")
        assert s.project.read() == {"main.cpp": "int main() { return 0; }\n", "result.txt": "made on the server\n"}


if __name__ == "__main__":
    run_all(globals())
