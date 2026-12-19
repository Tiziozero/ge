-- TypeScript: JavaScript with types.
ge.syntax {
    name = "typescript",
    extensions = { "ts", "mts", "cts", "tsx" },

    keyword = {
        "break", "case", "catch", "const", "continue", "debugger", "default", "delete",
        "do", "else", "export", "extends", "finally", "for", "if", "import", "in",
        "instanceof", "let", "new", "return", "super", "switch", "this", "throw", "try",
        "typeof", "var", "void", "while", "with", "yield", "async", "await", "of",
        "static", "get", "set", "from", "as",
        "implements", "namespace", "module", "declare", "abstract", "readonly", "private",
        "protected", "public", "keyof", "infer", "is", "satisfies", "unique",
    },
    -- The name after these is the one being declared.
    declare = { "function", "class", "interface", "type", "enum" },
    builtin = {
        "console", "window", "document", "globalThis", "Math", "JSON", "Object", "Array",
        "String", "Number", "Boolean", "Promise", "Date", "Map", "Set", "Symbol", "Error",
        "RegExp", "parseInt", "parseFloat", "require", "exports",
        "Partial", "Required", "Readonly", "Record", "Pick", "Omit", "ReturnType",
    },
    constant = { "true", "false", "null", "undefined", "NaN", "Infinity" },
    type = { "string", "number", "boolean", "bigint", "symbol", "object", "any", "unknown", "never" },

    line_comment = "//",
    block_comment = { "/*", "*/" },
    strings = "\"'`",
    escape = "\\",
    word_chars = "$",
}
