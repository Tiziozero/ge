-- JavaScript.
ge.syntax {
    name = "javascript",
    extensions = { "js", "mjs", "cjs", "jsx" },

    keyword = {
        "break", "case", "catch", "const", "continue", "debugger", "default", "delete",
        "do", "else", "export", "extends", "finally", "for", "if", "import", "in",
        "instanceof", "let", "new", "return", "super", "switch", "this", "throw", "try",
        "typeof", "var", "void", "while", "with", "yield", "async", "await", "of",
        "static", "get", "set", "from", "as",
    },
    -- The name after "function" or "class" is the one being declared.
    declare = { "function", "class" },
    builtin = {
        "console", "window", "document", "globalThis", "Math", "JSON", "Object", "Array",
        "String", "Number", "Boolean", "Promise", "Date", "Map", "Set", "Symbol", "Error",
        "RegExp", "parseInt", "parseFloat", "require", "module", "exports",
    },
    constant = { "true", "false", "null", "undefined", "NaN", "Infinity" },

    line_comment = "//",
    block_comment = { "/*", "*/" },
    -- Backtick template strings can span lines.
    strings = "\"'`",
    escape = "\\",
    word_chars = "$",
}
