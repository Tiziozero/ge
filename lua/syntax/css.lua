-- CSS. Inside { }, a name before a colon is a property.
ge.syntax {
    name = "css",
    extensions = { "css" },

    properties = true,
    word_chars = "-",
    constant = {
        "none", "auto", "inherit", "initial", "unset", "transparent", "currentColor",
        "block", "inline", "inline-block", "flex", "grid", "contents",
        "absolute", "relative", "fixed", "sticky", "static",
        "solid", "dashed", "dotted", "hidden", "visible", "bold", "normal", "important",
    },
    builtin = { "rgb", "rgba", "hsl", "hsla", "var", "calc", "min", "max", "clamp", "url" },

    block_comment = { "/*", "*/" },
    strings = "\"'",
    escape = "\\",
    -- At-rules such as @media, colors such as #f4a0b8, and #ids.
    directive = "@#",
}
