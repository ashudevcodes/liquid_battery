# liquid-battery

- [Xfce-panel](https://docs.xfce.org/xfce/xfce4-panel/start)
  
<kbd><img src="./assets/xfce_plugin_image.png"/></kbd>



- [Waybar](https://github.com/alexays/waybar)

<kbd><img src="./assets/waybar_plugin_image.png"/></kbd>

<kbd><img src="./assets/v3.png"/></kbd>
<kbd><img src="./assets/v3_chagring.png"/></kbd>


Animated battery indicator plugin for the XFCE panel and Waybar.
liquid wave that fills alive based on charge level and state.

## Features

- Smooth animated wave
- Color shifts by state: green (charging), red (≤10%), orange (≤20%), gray (normal)
- Wave amplitude reacts to: charging progress, hover, battery drop, state change
- Notify on State Changes

## Dependencies

- GTK+ 3
- GLib / GIO
- libxfce4panel [if using xfce4-panel]

## Build & Install

```sh
# build -> ./build/libliquid-battery-xfce.so OR ./build/libliquid-battery-waybar.so
make xfce
make waybar

# install -> ~/.local/lib/waybar/modules/ OR ~/.local/lib/xfce4/panel/plugins/
make install-xfce
make install-waybar

# remove build dir and all installed files
make nuke-xfce
make nuke-waybar
```

Files land in:
- `~/.local/lib/xfce4/panel/plugins/libliquid-battery.so`
- `~/.local/share/xfce4/panel/plugins/liquid-battery.desktop`

After install,
if you are using xfce4-panel then go to xfce4-panel **Panel Preferences → Items →** then choos liquid-battery.

else if you are in waybar go to you wayland config and add this
```
  "modules-right": [
	"cffi/battery",
  ],

  "cffi/battery": {
	"module_path": "/home/<YOUR-USERNAME>/.local/lib/waybar/modules/libliquid-battery.so"
  }
```

## TODO

- add a way to change ui and behavior using config.
- runtime config changes
