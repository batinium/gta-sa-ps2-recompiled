# stb_image v2.30

Unmodified `stb_image.h` of https://github.com/nothings/stb (commit 013ac3beddff3dbffafd5177e7972067cd2b5083), by Sean
Barrett and contributors, public domain or MIT (see LICENSE). The launcher uses it to read the PNG, JPEG and GIF pictures in
a release's notes (`launcher/model/notes_images.cpp`): only those three formats are compiled in, from memory, never from a
file, with a size limit.
