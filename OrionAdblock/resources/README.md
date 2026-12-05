# uBlock Origin resources

`ubo-resources.json` holds the scriptlets (`##+js(...)` rules) and redirect
resources (`$redirect=...` rules) of [uBlock Origin](https://github.com/gorhill/uBlock),
release in `UBO_VERSION`, converted to adblock-rust's `Resource` format by
`../tools/generate_resources.mjs`. The library embeds the file
(`orion_adblock_engine_use_builtin_resources`).

uBlock Origin and these resources are licensed under the GNU General Public
License v3.0 (https://github.com/gorhill/uBlock/blob/master/LICENSE.txt), not
under this repository's license.

To update, check out a newer uBlock Origin release and regenerate:

```
git clone --depth 1 --branch <tag> https://github.com/gorhill/uBlock
node OrionAdblock/tools/generate_resources.mjs uBlock <tag>
```
