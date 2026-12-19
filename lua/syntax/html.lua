-- HTML. Tag names, attributes and their quoted values are colored; text between tags is not.
ge.syntax {
    name = "html",
    extensions = { "html", "htm" },

    markup = true,
    block_comment = { "<!--", "-->" },
    strings = "\"'",
    -- Attribute names such as data-id and aria-label.
    word_chars = "-",
}
