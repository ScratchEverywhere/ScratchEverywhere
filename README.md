<div align="center">

![Scratch Everywhere! logo](https://raw.githubusercontent.com/ScratchEverywhere/ScratchEverywhere/master/gfx/menu/logo.png)

[![Release version](https://img.shields.io/github/v/release/ScratchEverywhere/ScratchEverywhere?color=brightgreen&label=Download&style=for-the-badge)](#installation "Installation")
[![Discord](https://img.shields.io/discord/1408875318248345612?color=blue&labelColor=555555&label=&logo=discord&style=for-the-badge)](https://discord.gg/Y2gf5vZHpJ "Discord")
![Commits](https://img.shields.io/github/commit-activity/m/ScratchEverywhere/ScratchEverywhere?label=commits&style=for-the-badge)

A work-in-progress runtime made in C++ aimed to bring most Scratch 3 projects
over to 6-8th-generation gaming consoles, handheld platforms, and more!

<img alt="Runtime running a Scratch project on Wii U, Wii, and 3DS" src="docs/demo.gif" />
<br>
<sub>(Game shown is <a href="https://scratch.mit.edu/projects/1184969400">Hopper Heros</a> by pepper-prepper)</sub>

</div>

> [!WARNING]
> Scratch Everywhere! is a **work-in-progress**. Not all projects will run
> correctly, and some features from vanilla Scratch are not supported or are
> only supported on certain platforms. See the
> [limitations page](https://ScratchEverywhere.github.io/limitations) for more
> information.

## Documentation

Most of the documentation on how to use Scratch Everywhere! can be found on the
website: <https://ScratchEverywhere.github.io>.

## Features

Scratch Everywhere! supports various console-specific features such as
dual-screen support on 3DS and DS, as well as fetching usernames from the
console itself.

On top of this, it also supports various enhancements from other modded Scratch
editors, such as removing clone limits and stage boundaries, as well as running
projects at custom framerates. It also has some unique functionality, including
the ability to allow projects to load other projects, and custom extensions that
can expand its capabilities even further.

For more information on these features, see the
[Features page](https://ScratchEverywhere.github.io/features) on the website.

## Installation

Installation instructions for Scratch Everywhere! can be found on the
[website](https://ScratchEverywhere.github.io/install).

**Scratch Everywhere! does not come with any Scratch projects.** You will need
to download them yourself (for example, from the Scratch website or a modded
editor like TurboWarp) and place them onto your device. On platforms that can
connect to the internet, Scratch Everywhere! also supports downloading projects
from [ScratchBox](https://scratchbox.dev/), which has many projects designed for
Scratch Everywhere!, as well as from the official Scratch website.

## Controls

![Controls](docs/controls/all.png)

### Mouse

**3DS, PS Vita, Wii U GamePad, Handheld Switch:** Use the touchscreen.

**Wii Remote:** Use the Wii sensor bar to control the mouse.

**Playdate:** Set the project's Crank setting to _Both Axes_. Turn the crank to
move the mouse (hold B to move it up and down instead) and press A to click
while the crank is undocked.

**Other Controllers:** Enter Mouse Mode by holding L. Use the D-pad to move the
mouse, and press R to click.

## Settings

The behavior of the runtime can be changed with various settings. These include
changing the mapping of buttons to keys in the project or modifying the behavior
of some blocks. See the [website](https://ScratchEverywhere.github.io/settings)
for a list of all settings and what they do.

## Building

There are two primary methods of compiling Scratch Everywhere: **using Docker**
and **manual compilation**. Both methods are described on the
[website](https://ScratchEverywhere.github.io/build).

In addition, you can bundle a project with Scratch Everywhere! and create a
standalone application or game with the runtime!

## Contributors

Thank you to all the people who have helped with the development (and other
aspects) of this project!

<p align="center">
	<a href="https://github.com/ScratchEverywhere/ScratchEverywhere/graphs/contributors">
	  <img src="https://contrib.rocks/image?repo=ScratchEverywhere/ScratchEverywhere" />
	</a>
	<br>
	<sub>(Made with <a href="https://contrib.rocks">contrib.rocks</a>)</sub>
</p>

If you would like to contribute to Scratch Everywhere!, see our
[contributing guide](/CONTRIBUTING.md).

## Disclaimer

This project is not affiliated with Scratch, the Scratch Team, or any of the
supported platforms' parent companies or organizations.
