-- Python.
ge.syntax {
    name = "python",
    extensions = { "py", "pyw", "pyi" },

    keyword = {
        "and", "as", "assert", "async", "await", "break", "continue", "del", "elif", "else",
        "except", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda",
        "nonlocal", "not", "or", "pass", "raise", "return", "try", "while", "with", "yield",
        "match", "case",
    },
    -- The name after "def" or "class" is the one being declared.
    declare = { "def", "class" },
    builtin = {
        "print", "len", "range", "enumerate", "zip", "map", "filter", "sorted", "reversed",
        "sum", "min", "max", "abs", "round", "open", "input", "isinstance", "hasattr",
        "getattr", "setattr", "super", "iter", "next", "any", "all", "repr", "format",
        "self", "cls",
    },
    constant = { "True", "False", "None" },
    type = {
        "int", "float", "complex", "str", "bool", "bytes", "bytearray",
        "list", "dict", "set", "frozenset", "tuple", "object", "type",
    },

    line_comment = "#",
    -- Triple-quoted strings can span lines.
    long_strings = { { "\"\"\"", "\"\"\"" }, { "'''", "'''" } },
    strings = "\"'",
    escape = "\\",
    -- Decorators such as @property.
    directive = "@",
}
