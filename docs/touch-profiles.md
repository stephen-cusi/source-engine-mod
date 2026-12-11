# Touch profiles

Open **Options → Touch** in OpenGMoS to enable touch input, change horizontal
and vertical sensitivity, and configure on-screen buttons and press feedback.
In an active map, **Apply and edit layout** opens the layout editor. Tap a
button to select it, drag it to move it, or drag its highlighted lower-right
handle to resize it. The **Grid** and **Snap** switches control guides and
alignment independently. Tap **Visibility**, then tap a button to hide or
show it. Tap **Save** to return to the game.

The default halves of the screen control movement and view. Hold the on-screen
**Q** button and use a second finger to select an item from the spawn menu.
Tap **F1** to leave the spawn menu open for one-finger selection, then tap
**F1** again to close it. The on-screen key follows your F1 binding. OpenGMoS
sets F1 to `spawnmenu` when its existing binding is the stock help command.
**Z**, **Ctrl**, **Mouse 1**, **Mouse 2**, **Wheel Up**, and **Wheel Down** use
the same bindings as the corresponding hardware controls.
Hold either attack button and drag that finger to aim while a second finger
controls movement.

The left movement area uses a floating joystick. It rests near the lower left
and centers on the first movement touch. Drag in any direction to move
progressively. Releasing your finger stops movement and returns the thumb to
center. Existing movement regions and their bounds are used as-is.

## Profile format

OpenGMoS writes version 1 JSON profiles in the active game's `touch` directory.
Set `touch_config_file` to a filename such as `tablet.json` and use
`touch_reloadconfig` to reread it. The default for Garry's Mod is
`garrysmod/touch/default.json`. It is created when you first use touch.
A missing profile imports its matching older JSON or CFG from the game's
`cfg` directory. The original `cfg/touch.json` and `cfg/touch.cfg` map to
`touch/default.json`. Legacy files stay in place. Use `touch_loaddefaults`
to rebuild the current profile from the built-in layout.

Distribute the PNG files in `garrysmod/touch/` together with the compatible
OpenGMoS build. The engine creates or migrates the default profile on each
installation so updates can preserve the player's layout.

```json
{
  "version": 1,
  "settings": {
    "sensitivity_x": 120,
    "sensitivity_y": 90,
    "button_animation": true,
    "virtual_joystick": true,
    "joystick_deadzone": 0.15,
    "joystick_size": 0.125,
    "hide_in_spawnmenu": true,
    "show_grid": true,
    "snap_to_grid": true
  },
  "buttons": [
    {"name": "move", "type": "move", "bounds": [0, 0, 0.5, 1]},
    {"name": "look", "type": "look", "bounds": [0.5, 0, 1, 1]},
    {
      "name": "undo",
      "type": "key",
      "key": "z",
      "image": "touch/undo.png",
      "bounds": [0.19, 0.04, 0.25, 0.14],
      "rgba": [255, 255, 255, 205],
      "visible": true,
      "animate": false
    }
  ]
}
```

Button bounds are normalized as `[left, top, right, bottom]`. Later entries
take priority where buttons overlap. The `key` type accepts engine binding
names such as `q`, `ctrl`, `mouse1`, and `mwheelup`. The `command`
type accepts a console command in the `command` field. Set `toggle` to
`true` for a key or hold-style command that should remain active until its
next tap. Each button can disable animation with `"animate": false`, and
the global `touch_button_animation` option controls feedback for the whole
profile. Press animation changes the drawing only. Set `look_on_drag` to
`true` or `false` to choose whether dragging a held action also aims.

`joystick_size` is the joystick's radius as a fraction of the shorter
screen dimension. `joystick_deadzone` is the fraction of thumb travel
ignored at the center. Set `virtual_joystick` to `false` to use the
legacy invisible movement area.

With `hide_in_spawnmenu` enabled, controls stay visible over the spawn
menu only when their `show_in_spawnmenu` field is true. The default keeps
**F1**, **Edit** and **Menu** in place. These controls receive overlay taps.
Setting `hide_in_spawnmenu` to false shows all controls while leaving only
the allowlisted controls interactive over the menu. Other touches go to the
spawn menu. **Edit** closes the spawn menu before opening the editor.

The [complete spawn-menu example](touch-spawnmenu-example.json) includes
the F1 entry and allowlist. Copy it into `garrysmod/touch/` as a separate
profile, then select it with `touch_config_file touch-spawnmenu-example.json`.
It also includes touch keys for **C** and **Tab**. These follow the current
keyboard bindings, normally `+menu_context` and `+showscores`, and release
when the finger lifts.

PNG filenames are relative to the active game directory. Copy custom images
to `garrysmod/touch/` and reference them as `touch/name.png`. Images retain
their aspect ratio and alpha channel. Legacy VGUI material names remain
supported. The stock quick-save and quick-load buttons from older layouts
are removed on import. Controls with a custom binding or image are retained.
Use `touch_reloadconfig` after editing the file outside the game.
