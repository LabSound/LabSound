// SPDX-License-Identifier: BSD-2-Clause
// Copyright (C) 2015+, The LabSound Authors. All rights reserved.
//
// audiotexture - a thin command-line front end over the LabSound AudioTexture
// utility. Render an audio file to a time-aligned band-energy PNG.
//
// Usage:
//   audiotexture <input-audio> [output.png] [width] [height] [mirror] [overlap] [gamma]

#include "LabSound/extended/AudioTexture.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace lab;

static void print_usage(const char * argv0)
{
    printf("usage: %s <input-audio> [output.png] [width] [height] [mirror] [overlap] [gamma]\n", argv0);
    printf("  input-audio  path to an audio file (wav/mp3/ogg/flac/...)\n");
    printf("  output.png   output image path            (default: <input>.png)\n");
    printf("  width        image width  in pixels       (default: 1024)\n");
    printf("  height       image height in pixels       (default: 256)\n");
    printf("  mirror       0 or 1, symmetric pulse fill (default: 0)\n");
    printf("  overlap      RMS window smoothing, >=1.0  (default: 2.0)\n");
    printf("  gamma        color shadow-lift, >1 lifts  (default: 1.5, 1.0=off)\n");
}

int main(int argc, char ** argv)
{
    if (argc < 2)
    {
        print_usage(argv[0]);
        return 1;
    }

    const std::string inputPath = argv[1];
    std::string outputPath;
    if (argc >= 3)
    {
        outputPath = argv[2];
    }
    else
    {
        const size_t dot = inputPath.find_last_of('.');
        const size_t slash = inputPath.find_last_of("/\\");
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
            outputPath = inputPath.substr(0, dot) + ".png";
        else
            outputPath = inputPath + ".png";
    }

    AudioTextureConfig config;
    config.width = (argc >= 4) ? std::atoi(argv[3]) : 1024;
    config.height = (argc >= 5) ? std::atoi(argv[4]) : 256;
    config.mirror = (argc >= 6) ? (std::atoi(argv[5]) != 0) : false;
    config.overlap = (argc >= 7) ? static_cast<float>(std::atof(argv[6])) : 2.0f;
    config.gamma = (argc >= 8) ? static_cast<float>(std::atof(argv[7])) : 1.5f;
    if (config.width <= 0 || config.height <= 0)
    {
        printf("error: width and height must be positive\n");
        return 1;
    }

    const AudioTextureResult result = RenderAudioTextureFile(inputPath, config);
    if (!result.ok)
    {
        printf("error: %s\n", result.error.c_str());
        return 1;
    }
    printf("rendered %.3f seconds of audio (%d x %d%s)\n",
           result.data.durationSeconds, config.width, config.height,
           config.mirror ? ", mirrored" : "");
    if (!WriteAudioTexturePng(result.data, outputPath))
    {
        printf("error: failed to write %s\n", outputPath.c_str());
        return 1;
    }
    printf("wrote %s\n", outputPath.c_str());
    return 0;
}
