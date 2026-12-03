// The one translation unit that compiles stb_image (PNG reading for the glb check, zlib for compressed paks) and
// stb_image_write (PNG writing).
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "stb/stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"
