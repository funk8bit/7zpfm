# Native toolbar artwork

`toolbar-icons.png` is the Crisp filled icon sheet, generated with OpenAI's
built-in imagegen tool for this project on 2026-10-02. It contains original Add,
Extract, Test, Copy, Move, Delete and Info artwork; it is not copied from upstream
7-Zip or Apple's SF Symbols.

The PNG retains its original RGBA transparency. `about_resources.py` embeds its
exact bytes into the native executable. `ToolbarIcons.swift` selects each source
rectangle and renders it at the current toolbar size and display scale. It is
not a template image: AppKit preserves colors and applies disabled-state dimming.
No runtime source-tree paths, additional libraries or helper executables are used.

The source package includes this PNG and its rendering/build code. The project's
licence applies to this contributed resource.
