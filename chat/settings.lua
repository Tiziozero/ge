-- Copy this block into init.lua, then press F5 in the editor.
-- All fields are optional. Colours follow the active theme.
ge.set("chat", {
    name = "Astra",
    user = "You",
    title = "Chat",
    name_color = "iris",
    user_color = "foam",
    placeholder = "Ask a question...",
    width = 0,          -- 0 for automatic, or 200..4096 pixels (up to half the window)
    prefill = true,     -- include the visual selection when opening chat
    hints = true,       -- show keyboard reminders. Errors always appear.
})
