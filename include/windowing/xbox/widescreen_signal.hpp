#pragma once

// Tells the TV that the picture is 16:9, as retail titles do on the standard definition AV packs: the AV connector's
// widescreen line (SCART's switching pin) and the aspect bits in the video signal. Call after setting the video mode.
// Does nothing in HD and VGA modes: 720p and 1080i are always 16:9, and 480p and VGA carry no aspect signal.
void signalWidescreenToTV();
