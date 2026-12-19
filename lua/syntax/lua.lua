-- Lua, including ge's own init.lua.
ge.syntax {
    name = "lua",
    extensions = { "lua" },

    keyword = {
        "and", "break", "do", "else", "elseif", "end", "for", "goto", "if", "in",
        "local", "not", "or", "repeat", "return", "then", "until", "while",
    },
    -- The name after "function" is the one being declared.
    declare = { "function" },
    builtin = {
        "print", "pairs", "ipairs", "next", "select", "type", "tostring", "tonumber",
        "require", "error", "assert", "pcall", "xpcall", "setmetatable", "getmetatable",
        "rawget", "rawset", "rawequal", "rawlen", "unpack", "self",
        "table", "string", "math", "os", "io", "coroutine", "utf8", "debug",
    },
    constant = { "nil", "true", "false" },

    line_comment = "--",
    block_comment = { "--[[", "]]" },
    long_strings = { { "[[", "]]" } },
    strings = "\"'",
    escape = "\\",
}
