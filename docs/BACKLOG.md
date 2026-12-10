# Backlog


## [v0.2.1]

- split unit-tests and smoke-tests
- The patterns of 'bo ignore' in the repository of the project too — optional: a file
  `.bo-ignore` in its root, the way `.gitignore` works (the patterns travel with the
  project). It is used only when it is named in `config.yml` (`ignore_file`); without the key
  nothing changes. Its patterns work together with `ignore` of the config
- Add new command to client 'bo remote diff' (the local files against the server by md5)
- Add new client command 'bo remote run'
- Add new client command 'bo remote nowait-run'
- Add new client command 'bo remote ps' - look all or only running via bo (server config).
- Add new client command 'bo remote kill-process <regexp>' (discuss and server config)
- Add optional bo-config.yml to root of repository (need design of 'bo config init .').
- Add new optimization if hash match send to check ok.
- Fix 'bo sycn back' only which files not ignored.

## [v0.3.0]

- Redesign protocol to binary.

## Next Releases

- Prepare for ppa
- Redesign from bo_yaml to wsjcpp-yaml (need fix)
- Upload to several threads
- Add new commands ls, rm, sync
- Redesign work with database on https://github.com/sea5kg/sea5kg-sqlite3-wrapper

