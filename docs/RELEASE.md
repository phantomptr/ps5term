# Releasing PS5Term

These steps make a release that ProsperoStore
(via [ps5-homebrew-catalog](https://github.com/darkxex/ps5-homebrew-catalog)) can list.

## What the catalog requires

Checked against the catalog's `docs/submitting.md` and `catalog/verify.py` on 2026-11-07:

| Requirement | PS5Term |
|---|---|
| A published GitHub release with one `.zip` of the app folder, folder at the top | `dist/PS5Term-<version>.zip` contains `FAKE99260/` only |
| `sce_sys/param.json` committed, with `titleId` and a `contentVersion` raised every release | `FAKE99260`, `00.001.013` |
| A title ID no other listed app uses | `FAKE99260` is PS5Term's own record |
| Release tag equals the record's `version` | for example tag `00.001.006` |
| 512×512 icon at a stable URL pinned to the tag | `sce_sys/icon0.png`, 512×512 PNG |
| License agrees with GitHub's detection | `GPL-3.0-or-later` matches `GPL-3.0` |
| Description: one plain sentence, 200 characters at most | 141 characters |
| Category | `utilities` |

## Steps

1. Raise `contentVersion` in `sce_sys/param.json` .
2. Run the checks: `tools/test-terminal.sh` on macOS and Linux, the SSH suites
   (`tests/ssh/test_owned_server.py`, `test_owned_service.py`, `test_owned_sftp.py`,
   `test_owned_pq.py`) after `tools/build-owned-ssh-host.py`.
3. Build in the Linux container with the release definitions:

   ```sh
   APP_DEFINITIONS='PS5TERM_OWNED_SSH PS5TERM_OWNED_SFTP PS5TERM_LINUX_SUBSYSTEM PS5TERM_LINUX_PERSISTENCE PS5TERM_LINUX_SHARED_FOLDER PS5TERM_LINUX_NETWORK' bash tools/build.sh Folder
   python3 tools/package-app.py
   ```

4. Install that exact ZIP on a test console and check it opens, SSH works for both
   logins, and Linux starts.
5. Commit, push `main`, and wait until its Host tests pass (tags do not run them). Then tag
   that commit with the version (`00.001.006`), push the tag, and publish a GitHub
   release with the ZIP as its only asset. Paste its notes from
   [CHANGELOG.md](../CHANGELOG.md), which must be in the tagged commit.
6. Run `python3 tools/catalog-record.py` for the `apps/FAKE99260.json` record, or use
   the [submit page](https://prosperostore.net/submit/). Open the pull request from
   the account that owns `phantomptr/ps5term`.

Never replace a published asset. A fix is a new version with a new tag.

Before a release, copy the newest `client/src/data/supporters.json` from PS5Upload's `main` to
`site/thanks/supporters.json` and run `node scripts/supporters.mjs --write`.

After a release, refresh the website: "What's new" in `site/index.html` (all languages,
`node scripts/site-i18n.mjs --write`), pictures that show a version, and the example version in
the issue forms.

The release notes are in [CHANGELOG.md](../CHANGELOG.md). Start each line there with what
people get, in **bold**: the Discord's #releases shows exactly that part.
