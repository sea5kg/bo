# Backlog


## [v0.2.0]

- Restrict paths on server (allowed-dirs)
- split unit-tests and smoke-tests
- Add new command to client 'bo ignore' - .bo-ignore (the syntax of .gitignore)
- Add new command to client 'bo remote diff' (the local files against the server by md5)
- Add new command to client 'bo sync <file|dir|all>' for example 'bo sync .'
- Add new command to client 'bo sync -f <file|dir|all>' for example 'bo sync -f .'
- Add new command to client 'bo sync back <file|dir|all>'
- If the target host is linux: transfer the rights of a file (the mode) too

## Next Releases

- Redesign protocol to binary.
- Prepare for ppa
- On server side make a caches with last updates.
- Redesign from bo_yaml to wsjcpp-yaml (need fix)
- Upload to several threads
- Add new commands ls, rm, sync

