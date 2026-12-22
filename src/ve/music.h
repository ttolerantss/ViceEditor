// ViceEditor - music in the editor's menus.
//
// The game has no menu track that could be found (audio.rpf, 12-22), so the
// menus play what is in ViceEditor\Music, in random order: any format Windows
// itself can decode (mp3, m4a, flac, wav, wma, mka; not .opus or .ogg). It plays in the same sound
// session as clip sound, which sound::muteGame leaves alone.
#pragma once

namespace ve::music {

void play(float volume); // every tick while a menu shows; fades in
void stop();             // fades out; the track goes on from there next time
bool any();              // there is something to play (looked up every few seconds)
void shutdown();

} // namespace ve::music
