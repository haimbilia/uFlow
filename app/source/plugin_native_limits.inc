R"lua(
-- Capture the primitives before package code can change globals.
local len, check, integer = rawlen, assert, math.tointeger
local kind, pairs, set, call = type, pairs, rawset, table.pack
local strings, tables = string, table
local substr, lower, upper, reverse = strings.sub, strings.lower, strings.upper, strings.reverse
local find, match, replace, repeatString = strings.find, strings.match, strings.gsub, strings.rep
local byte, char = strings.byte, strings.char
local concat, sort, insert, remove, unpack = tables.concat, tables.sort, tables.insert, tables.remove, tables.unpack
local checkpoint = pluginCheckpoint
pluginCheckpoint = nil
local function text(s, max)
    checkpoint()
    check(kind(s) == "string" and #s <= max, "Plugin string size limit")
    return s
end
local function count(t)
    checkpoint()
    check(kind(t) == "table" and len(t) <= 1024, "Plugin table size limit")
    return len(t)
end
for k in pairs(strings) do set(strings, k, nil) end
strings.len = function(s) return #s end
strings.sub = function(s, i, j) return substr(text(s, 32768), i, j) end
strings.lower = function(s) return lower(text(s, 32768)) end
strings.upper = function(s) return upper(text(s, 32768)) end
strings.reverse = function(s) return reverse(text(s, 32768)) end
strings.byte = function(s, i, j) return byte(text(s, 1024), i, j) end
strings.char = function(...) checkpoint(); return char(...) end
strings.find = function(s, p, i, plain) return find(text(s, 4096), text(p, 128), i, plain) end
strings.match = function(s, p, i) return match(text(s, 4096), text(p, 128), i) end
strings.gsub = function(s, p, r, n)
    if kind(r) == "string" then text(r, 256) end
    return replace(text(s, 4096), text(p, 128), r, n)
end
strings.rep = function(s, n, sep)
    sep = sep or ""
    text(s, 32768); text(sep, 32768)
    n = integer(n)
    check(n and n <= 32768 and (n <= 0 or (#s + #sep) * n <= 32768), "Plugin repeat limit")
    return repeatString(s, n, sep)
end
for k in pairs(tables) do set(tables, k, nil) end
tables.pack = call
tables.insert = function(t, ...) count(t); return insert(t, ...) end
tables.remove = function(t, i) count(t); return remove(t, i) end
tables.sort = function(t, cmp) count(t); return sort(t, cmp) end
local function range(t, first, last)
    local n = count(t)
    first, last = integer(first or 1), integer(last or n)
    check(first and last and first >= 1 and last <= 1024, "Plugin table range limit")
    return first, last
end
tables.unpack = function(t, i, j) i,j = range(t,i,j); return unpack(t,i,j) end
tables.concat = function(t, sep, i, j)
    i,j = range(t,i,j); return concat(t,text(sep or "",256),i,j)
end
)lua"
