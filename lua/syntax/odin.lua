-- Odin.
ge.syntax {
    name = "odin",
    extensions = { "odin" },

    keyword = {
        "package", "import", "foreign", "proc", "struct", "enum", "union", "bit_set", "bit_field",
        "map", "dynamic", "matrix", "distinct", "using", "defer", "return", "if", "else", "when",
        "for", "in", "not_in", "do", "switch", "case", "fallthrough", "break", "continue",
        "or_else", "or_return", "or_break", "or_continue", "cast", "transmute", "auto_cast",
        "where", "context", "asm",
    },
    builtin = {
        "len", "cap", "size_of", "align_of", "offset_of", "type_of", "type_info_of", "typeid_of",
        "swizzle", "complex", "quaternion", "real", "imag", "jmag", "kmag", "conj",
        "expand_values", "min", "max", "abs", "clamp", "soa_zip", "soa_unzip",
        "make", "new", "free", "delete", "append", "clear", "reserve", "resize", "copy",
        "raw_data", "panic", "assert", "unreachable",
    },
    constant = { "true", "false", "nil" },
    type = {
        "bool", "b8", "b16", "b32", "b64",
        "int", "uint", "uintptr", "i8", "i16", "i32", "i64", "i128", "u8", "u16", "u32", "u64", "u128",
        "f16", "f32", "f64", "complex32", "complex64", "complex128",
        "quaternion64", "quaternion128", "quaternion256",
        "rune", "string", "cstring", "rawptr", "typeid", "any", "byte",
    },

    line_comment = "//",
    block_comment = { "/*", "*/" },
    -- Backtick strings are raw and may span lines; single quotes hold runes.
    strings = "\"'`",
    escape = "\\",
    -- Directives such as #partial and attributes such as @(private).
    directive = "#@",
}
