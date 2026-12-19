-- Gala. Every name in these lists is colored by what it is.
ge.syntax {
    name = "gala",
    extensions = { "gala" },

    keyword = {
        "struct", "union", "tagged", "enum", "return", "if", "else", "while", "for", "otherwise",
        "extern", "export", "forward", "break", "continue", "import", "alias", "from",
    },
    -- Like keywords, but the name that follows is a function being declared.
    declare = { "fn" },
    -- Builtin compiler and type operations.
    builtin = { "cast", "transmute", "len", "size_of", "any", "type_id" },
    constant = { "true", "false" },
    type = {
        "bool", "byte", "string",
        "f16", "f32", "f64",
        "i8", "i16", "i32", "i64", "int",
        "u8", "u16", "u32", "u64",
    },

    line_comment = "//",
    block_comment = { "/*", "*/" },
    strings = "\"",
    escape = "\\",
}
