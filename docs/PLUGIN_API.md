# Develop a uFlow media plugin

Media plugin API 1 lets a plugin supply missing front covers, full sleeves, and game metadata for Wii U, Wii, and GameCube. Each plugin adds a download action to **Settings → Media** and can declare switches in **General → Plugins → [plugin name] → Settings**.

**Availability.** API 1 is planned for the next uFlow release after 2026.12.2. To test a plugin, use a build that has **Settings → General → Plugins**.

## Write your first plugin

Save the following as `WiiCovers.ufplugin` using UTF-8 without a BOM and LF line endings. The very first line identifies the format. A hand-written Lua 5.4 file is directly installable. This example requests a front cover from GameTDB for US Wii disc IDs such as `RMGE01`.

```lua
-- uFlow media plugin 1
return {
    api = 1,
    id = "example-wii-covers",
    name = "Wii Covers",
    version = "1.0.0",
    action = "Download US Wii front covers",
    domains = { "art.gametdb.com" },
    record = "game",
    key = "id",
    settings = {
        { id = "front", label = "Front covers", enabled = true }
    },

    identify = function(platform, titleId, productCode, companyCode)
        if platform == "wii" and titleId:match("^%w%w%we%w%w$") then
            return titleId:upper()
        end
        return ""
    end,

    artwork = function(platform, lookupId, kind, language)
        if kind == "front" and isEnabled("front") then
            return { "https://art.gametdb.com/wii/cover/US/" .. lookupId .. ".png" }
        end
        return {}
    end,

    database = function(platform) return "" end,
    metadata = function(language) return {} end
}
```

## Install and test

1. Copy the file to `SD:/wiiu/apps/uFlow/plugin-inbox/`. Create the folder if necessary.
2. Choose **Settings → General → Plugins → Install plugin from SD → WiiCovers.ufplugin**. Open **Wii Covers → Settings** to see the **Front covers** switch.
3. In **Settings → Media**, enable a front-cover destination that applies to your test title. Run **Download US Wii front covers** with a matching game that has no cover. Run it again to verify that uFlow skips the existing file.
4. To test a revision, replace the inbox file and install it again. Keep the plugin and option IDs stable so users retain their preferences. Uninstalling removes the action and keeps downloaded media and saved settings.

## API 1 reference

The file can contain up to 256 KiB of Lua source and must return one table. uFlow provides restricted base, string, table, and math functions and manages HTTPS transfers, SD writes, progress, and cancellation.

| Descriptor field | What to provide |
| --- | --- |
| `api`, `id` | Integer `1` and a unique ID of 1–64 lowercase ASCII letters, digits or hyphens. |
| `name`, `version`, `action` | Nonempty strings for the installed name, version and download action, up to 80, 32 and 96 bytes respectively. |
| `domains` | A list of up to eight lowercase hostnames. Supply direct HTTPS URLs on these hosts. The downloader does not follow redirects. |
| `record`, `key` | The repeating XML record tag and its direct child containing the lookup ID. Both fields are required, including for artwork-only plugins. |
| `settings` | Optional ordered list of up to 16 switches. Each has a unique `id`, a visible `label`, and a boolean `enabled` default. Read the saved value with `isEnabled(id)`. |

All four callbacks are required. Settings are captured at the start of each download.

| Callback | Inputs and result |
| --- | --- |
| `identify(platform, titleId, productCode, companyCode)` | Platform is `wiiu`, `wii`, or `gamecube`. uFlow passes a lowercase title ID and, when available for Wii U, product and company codes from `meta.xml`. Return the provider's lookup ID or `""` to skip this game. |
| `artwork(platform, lookupId, kind, language)` | Kind is `front` or `sleeve`. Return up to 12 JPEG or PNG URLs in preference order, or `{}` to skip. Language is the console tag, such as `en`, `fr`, or `zht`. |
| `database(platform)` | Return a ZIP URL or `""` to skip metadata. Put the XML database in the first ZIP entry. Each distinct URL is fetched once per run when there are missing records to look up. |
| `metadata(language)` | Called on a matching XML record. Return a table with any of these string fields: `title`, `description`, `developer`, `publisher`, `genres`, `region`, `age_rating`, `release_date`, `max_players`. Return `{}` to skip the record. |

Inside `metadata`, use `xmlText(child)` for a direct child's text and `xmlAttr(child, attribute)` for its attribute. For example, given `<locale lang="EN"><synopsis>…</synopsis></locale>`, `xmlLocalized("locale", "lang", "EN", "synopsis")` reads the English synopsis. An empty language value accepts any locale with that field. Missing values return `""`.

## Working example

The GameTDB plugin implements regional artwork fallback, localized XML metadata, and three independent switches. Its repository includes the TypeScript source, reproducible build, and single installable file. [GameTDB v1.0.0 source and build instructions](https://github.com/haimbilia/GameTDB-Plugin-for-uFlow/tree/v1.0.0)
