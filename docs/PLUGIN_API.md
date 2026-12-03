# Develop a uFlow plugin

The uFlow plugin API lets you add commands to the dashboard, work with the current game library, and save preferences and plugin data between sessions. Players install a single `.ufplugin` file and find its commands and settings under **Settings → General → Plugins**.

**Availability.** Plugin API 1 is planned for the next public release after 2026.12.2. The bookmark example requires a build with general plugin actions. GameTDB also works on the earlier media-provider preview.

## Write your first plugin

Library Bookmark adds two commands. One remembers the selected game. The other selects that game again when it is in the current view. Save the following as `LibraryBookmark.ufplugin` in UTF-8 without a BOM. You can also download the [installable example](https://raw.githubusercontent.com/haimbilia/uFlow/main/examples/plugins/LibraryBookmark.ufplugin).

```lua
-- uFlow plugin 1
return {
    api = 1,
    id = "library-bookmark",
    name = "Library Bookmark",
    version = "1.0",
    settings = {
        { id = "show-name", label = "Show game name", enabled = true }
    },
    actions = {
        { id = "remember", label = "Bookmark current game" },
        { id = "recall", label = "Go to bookmarked game" }
    },

    run = function(action, view, state)
        if action == "remember" then
            local game = view.game(view.selected)
            if not game then return "Select a game first." end
            if game.titleId == "" then return "This game has no title ID." end
            state.title = game.titleId
            state.library = game.libraryId
            if isEnabled("show-name") and #game.name <= 160 then
                return "Bookmarked: " .. game.name
            end
            return "Bookmark saved."
        end

        if not state.title then return "Save a bookmark first." end
        local index = view.find(state.title, state.library)
        if index then
            return { select = index, message = "Bookmarked game selected." }
        end
        return "The bookmarked game is outside the current library view."
    end
}
```

## Install and test

1. Copy `LibraryBookmark.ufplugin` to `SD:/wiiu/apps/uFlow/plugin-inbox/`. Create the folder if needed.
2. Select a game in your library. Open **Settings → General → Plugins → Install plugin from SD** and choose the file.
3. Open **Library Bookmark → Bookmark current game**. Back out, browse to another title, then open **Library Bookmark → Go to bookmarked game**. Return to the library to see the selection.
4. Under **Library Bookmark → Settings**, turn **Show game name** off and try bookmarking again. The confirmation now reads “Bookmark saved.”
5. To update a plugin, replace its inbox file and install it again. Keeping the same plugin ID and setting IDs preserves user data. Uninstalling unregisters the commands. Preferences, the plugin’s saved state, and any media it downloaded stay on the SD.

## API 1 reference

A `.ufplugin` is a Lua 5.4 text program of up to 256 KiB. Its first line is `-- uFlow plugin 1`. Return a descriptor table with the fields below. A plugin can expose menu actions, a media provider, or both.

| Field | Contract |
| --- | --- |
| `api`, `id` | Integer `1` and a unique stable ID of 1–64 lowercase ASCII letters, digits, or hyphens. |
| `name`, `version` | User-facing strings of up to 80 and 32 bytes respectively. |
| `settings` | Optional list of up to 16 switches with unique `id`, `label`, and boolean `enabled` default. Read the saved value with `isEnabled(id)`. |
| `actions` | Up to 16 commands, in display order. Each has a unique `id` (1–48 lowercase letters, digits, or hyphens) and a nonempty `label` (up to 96 bytes). |
| `run(actionId, view, state)` | Required when declaring actions. uFlow calls it when the user activates a command. |
| `media` | Optional provider table. Registering it adds a download action to **Settings → Media** and the plugin’s own menu. |

### Library and selection

| Field or function | Result |
| --- | --- |
| `view.count`, `view.selected` | Number of games in the current filtered and sorted view, and the one-based selected position. An empty view has count and selection zero. |
| `view.game(i)` | A table with `name`, `titleId`, `libraryId`, `publisher`, `favorite` and `installed`. An out-of-range index returns `nil`. Game data is read-only from the host’s perspective. |
| `view.find(titleId, libraryId)` | One-based position of the first matching game in this view, or `nil`. Store identifiers to remember a game across sessions because positions can change. |
| `view.language` | Console language tag, such as `en` or `fr`. |

Return a short string to display a message, or a table such as `{ message = "Game selected.", select = 2 }` to also change the dashboard selection. Both table fields are optional. Messages can contain up to 256 bytes. Returning `nil` completes the command silently.

### Plugin state and execution

`state` is a private table of string keys and string values. Set a key to `nil` to delete it. uFlow commits the changes after a successful action and validates the result first. A failing action keeps the previous state and selection. Each plugin may store up to 48 keys, 2 KiB per value, and 16 KiB total for keys and values. Keys use the same format as action IDs.

Actions are short, user-invoked callbacks. The runtime provides restricted base, string, table, and math functions, with limits on execution and memory. uFlow owns file access and network transfers. The settings, action, state and library interfaces work independently of media downloads.

### Optional media provider

Place `action`, `domains`, `record`, `key`, and the four callbacks below inside `media`. The host runs downloads in the background, respects the user’s media folders, and skips existing files. The original `-- uFlow media plugin 1` format with top-level provider fields is supported for released plugins such as GameTDB 1.0.0.

| Callback | Result |
| --- | --- |
| `identify(platform, titleId, productCode, companyCode)` | Return a provider lookup ID or an empty string to skip. Media scanning supplies Wii U, Wii and GameCube titles. |
| `artwork(platform, lookupId, kind, language)` | For `front` or `sleeve`, return up to 12 JPEG/PNG HTTPS URLs in preference order, or an empty list to skip. URLs must use one of the declared hosts. |
| `database(platform)` | Return a direct ZIP URL whose first entry is XML, or an empty string to skip metadata. |
| `metadata(language)` | Return the supported metadata fields for the current XML record. Read child text, attributes or localized fields with `xmlText`, `xmlAttr` and `xmlLocalized`. |

## Working examples

- **Library Bookmark** uses the core API for commands, settings, library selection and saved state. [Example source](https://github.com/haimbilia/uFlow/blob/main/examples/plugins/LibraryBookmark.ufplugin)
- **GameTDB** uses the media provider interface to download front covers, full sleeves and game metadata. [GameTDB source and build instructions](https://github.com/haimbilia/GameTDB-Plugin-for-uFlow/tree/v1.0.0) · [Detailed provider fields and callbacks](https://github.com/haimbilia/GameTDB-Plugin-for-uFlow/blob/v1.0.0/API.md)
