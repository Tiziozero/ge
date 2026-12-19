-- C and C headers.
ge.syntax {
    name = "c",
    extensions = { "c", "h" },

    keyword = {
        "break", "case", "continue", "default", "do", "else", "enum", "extern", "for", "goto",
        "if", "inline", "register", "restrict", "return", "sizeof", "static", "struct",
        "switch", "typedef", "union", "volatile", "while", "const", "auto",
        "_Static_assert", "_Alignas", "_Alignof", "_Generic", "_Noreturn", "_Thread_local",
    },
    constant = { "true", "false", "NULL" },
    type = {
        "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned",
        "bool", "_Bool", "size_t", "ptrdiff_t", "intptr_t", "uintptr_t",
        "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
    },

    line_comment = "//",
    block_comment = { "/*", "*/" },
    strings = "\"'",
    escape = "\\",
    -- Lines such as #include and #define.
    directive = "#",
}
