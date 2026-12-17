# DOOM for the WiFi Pineapple Pager: the engine

This is a modified version of [doomgeneric](https://github.com/ozkl/doomgeneric), changed since January 2026 to run on the Hak5 WiFi Pineapple Pager. Every change is in this repository's history. The payload, the build script, the tests and the documentation are in [doom-pager](https://github.com/lmacken/doom-pager).

It contains code from:

- [id Software's DOOM](https://github.com/id-Software/DOOM)
- [Chocolate Doom](https://github.com/chocolate-doom/chocolate-doom), by Simon Howard and its contributors, with the OPL emulator of [DOSBox](https://www.dosbox.com/)
- [doomgeneric](https://github.com/ozkl/doomgeneric), by ozkl, and its Linux console backend, by Techflash
- [Crispy Doom](https://github.com/fabiangreffrath/crispy-doom), by Fabian Greffrath and its contributors, with the frame interpolation by Lexi Mayfield (LexiMax) and brightmap tables adapted from [Doom Retro](https://github.com/bradharding/doomretro), by Brad Harding
- [Woof](https://github.com/fabiangreffrath/woof), by Roman Fomin, Fabian Greffrath and its contributors, after PrBoom+um by Christoph Oelckers

The [credits](https://github.com/lmacken/doom-pager/blob/main/CHANGELOG.md#credits) say what was taken from each. The source files keep their authors' notices. All of it is free software under the [GNU GPL, version 2](LICENSE).

What follows is doomgeneric's own README.

# doomgeneric
The purpose of doomgeneric is to make porting Doom easier.
Of course Doom is already portable but with doomgeneric it is possible with just a few functions.

To try it you will need a WAD file (game data). If you don't own the game, shareware version is freely available (doom1.wad).

# porting
Create a file named doomgeneric_yourplatform.c and just implement these functions to suit your platform.
* DG_Init
* DG_DrawFrame
* DG_SleepMs
* DG_GetTicksMs
* DG_GetKey

|Functions            |Description|
|---------------------|-----------|
|DG_Init              |Initialize your platfrom (create window, framebuffer, etc...).
|DG_DrawFrame         |Frame is ready in DG_ScreenBuffer. Copy it to your platform's screen.
|DG_SleepMs           |Sleep in milliseconds.
|DG_GetTicksMs        |The ticks passed since launch in milliseconds.
|DG_GetKey            |Provide keyboard events.
|DG_SetWindowTitle    |Not required. This is for setting the window title as Doom sets this from WAD file.

### main loop
At start, call doomgeneric_Create().

In a loop, call doomgeneric_Tick().

In simplest form:
```
int main(int argc, char **argv)
{
    doomgeneric_Create(argc, argv);

    while (1)
    {
        doomgeneric_Tick();
    }
    
    return 0;
}
```

# sound
Sound is much harder to implement! If you need sound, take a look at SDL port. It fully supports sound and music! Where to start? Define FEATURE_SOUND, assign DG_sound_module and DG_music_module.

# platforms
Ported platforms include Windows, X11, SDL, emscripten. Just look at (doomgeneric_win.c, doomgeneric_xlib.c, doomgeneric_sdl.c).
Makefiles provided for each platform.

## emscripten
You can try it directly here:
https://ozkl.github.io/doomgeneric/

emscripten port is based on SDL port, so it supports sound and music! For music, timidity backend is used.

## Windows
![Windows](screenshots/windows.png)

## X11 - Ubuntu
![Ubuntu](screenshots/ubuntu.png)

## X11 - FreeBSD
![FreeBSD](screenshots/freebsd.png)

## SDL
![SDL](screenshots/sdl.png)
