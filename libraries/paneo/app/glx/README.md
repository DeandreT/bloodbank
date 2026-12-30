# Experimental Linux GLX display

`paneo.app.glx` owns one X11 connection, a parent drawable and an optional
child. Each drawable gets a separate double-buffered GLX compatibility
context. The package uses Linux x86-64, Xlib, desktop OpenGL, Cairo and a
system sans font. Its C11 service requires the development headers and
link libraries for `X11`, `X11-xcb`, `xcb`, `GL`, `cairo` and `m`. The provider has no UI
package dependency.

The [MIT license](LICENSE) covers the provider. System libraries and fonts
remain separate dependencies. Use `paneo.app.glx` at `libraries/paneo/app/glx`
and grant FFI access directly. Opening a display is explicit. The host's
renderer options do not select GLX.

## Isolated checks

From this package root with Blood 0.0.27 and the development libraries
above, check keyboard routing and the missing-display error together:

```sh
env -u DISPLAY -u WAYLAND_DISPLAY -u CARMINE_XVFB blood test --engine native keyboard_tests.blood no_display_tests.blood
```

The package compiles `surface.c`. The separate C keyboard fixture in
`tests/keyboard.c` stays outside the package's link inputs.
