# Omarchy's browser icon

Omaweb's desktop entry names `omarchy-browser`, upstream Omarchy's browser
icon, so every Omarchy icon set shows its own browser drawing for it.
`omarchy-browser.svg` is the one shown where no set draws one: upstream's
Papercraft drawing (`icons/papercraft/omarchy-browser.svg.tpl` at
omacom/omarchy e6aec9716dbb8748e0d4e66ff927cb7b04a2e17a, the commit
Omarchy A pins) drawn once in the default theme's (Tokyo Night's) colours
with Omarchy A's palette roles (`omarchy-theme-icon-palette`). It is
Omarchy's work, MIT licensed: copyright David Heinemeier Hansson, see
`OMARCHY-LICENSE`, installed beside Omaweb's own license.

# Content filter rules

`rules.json` is a WebKit content-blocker list: third-party HTTP(S) requests to
6,540 exact hosts from the AdAway default blocklist (mobile ads, trackers and
analytics) are blocked, plus eight rules for embedded social widgets and SDKs.
First-party visits to those hosts still work. `rules.version` is the SHA-256
of `rules.json`; Omaweb uses it as the identifier of the compiled filter in
its cache, so a new list is compiled once and then loaded from
`$XDG_CACHE_HOME/omaweb/filters`.

The list, its regeneration tool and the way Omaweb uses it are Berkay
Kösebay's work, from his Omarchy Web browser (OrchardLinux/omarchy-a#193).

## Source and redistribution

The hosts come from Kicelo, Dominik Schuermann and the AdAway contributors,
under Creative Commons Attribution 3.0 Unported. The hosts entries were
converted to third-party WebKit blocking rules, the loopback alias was
omitted and the eight widget rules were added. The generated list is
distributed under the same license.
[Pinned upstream source and credits](https://github.com/AdAway/adaway.github.io/blob/f39ba0a523564447dfa94e40327c1a14c02304dc/hosts.txt)
· [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)

To reproduce the list, run this in the repository root. For an update,
choose the new upstream commit, check its license and changes, then update
the pin and the counts here. Ship `rules.json` and `rules.version` together.

```sh
rev=f39ba0a523564447dfa94e40327c1a14c02304dc
curl -fLsS "https://raw.githubusercontent.com/AdAway/adaway.github.io/$rev/hosts.txt" -o /tmp/adaway-hosts.txt
python3 tools/update-web-filter.py /tmp/adaway-hosts.txt
```
