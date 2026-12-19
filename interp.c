/* ***********************************************
 *   Doubles the sample rate of a WAV file by using linear interpolation.
 *
 *   Creator: Matthieu 'Rubisetcie' Carteron
 *   Forked from: Simontime's interp repository
 * ***********************************************/

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "int24.h"

#define MIN(a, b) ((a)<(b)?(a):(b))
#define MAX(a, b) ((a)>(b)?(a):(b))

#define CHECK_MAGIC(a, b)   ((*(int*)(&(a))) == (*(int *)(&(b))))
#define SET_MAGIC(a, b)     ((*(int*)(&(a))) = (*(int *)(&(b))))

/* Definition of the WAV position peak */
typedef struct PeakPos
{
    float   value;
    int32_t position;
} PeakPos;

/* Definition of the WAV header structure */
typedef struct WavHeader
{
    char    chunkId[4];
    int32_t chunkSize;
    char    format[4];
    char    subChunk1Id[4];
    int32_t subChunk1Size;
    int16_t audioFormat;
    int16_t numChannels;
    int32_t sampleRate;
    int32_t byteRate;
    int16_t blockAlign;
    int16_t bitsPerSample;
} WavHeader;

/* Definition of the WAV Fact chunk mandatory for non-PCM formats (like IEEE float) */
typedef struct WavFact
{
    char    chunkId[4];
    int32_t chunkSize;
    int32_t sampleLength;
} WavFact;

/* Definition of the WAV Peak chunk */
typedef struct WavPeak
{
    char    chunkId[4];
    int32_t chunkSize;
    int32_t version;
    int32_t timeStamp;
    PeakPos peak[];
} WavPeak;

/* Definition of the WAV data chunk */
typedef struct WavData
{
    char    chunkId[4];
    int32_t chunkSize;
} WavData;

/* Global variables */
static int16_t  g_AudioFormat;
static int16_t  g_BitsPerSample;
static int16_t  g_NumChannels;
static int32_t  g_ByteRate;
static int32_t  g_SampleRate;
static int32_t  g_SampleLength;
static int32_t  g_TotalSize;
static size_t   g_PeakChunkLength;
static WavPeak *g_PeakChunk = NULL;

static const char *g_Filename;
static int         g_Verbose = 0;

/* Reads the WAV header from a file */
static inline int parseWavHeader(FILE *f)
{
    WavHeader header;
    WavFact fact;
    WavData data;
    register size_t i, j;
    char chunk[32];

    /* Reading the header */
    fread(&header, sizeof(WavHeader), 1, f);

    if (!CHECK_MAGIC(header.chunkId, "RIFF"))
        return 0;

    g_AudioFormat   = header.audioFormat;
    g_BitsPerSample = header.bitsPerSample;
    g_NumChannels   = header.numChannels;
    g_SampleRate    = header.sampleRate;
    g_ByteRate      = header.byteRate;

    /* If the format is PCM */
    if (header.audioFormat == 1)
    {
        if (g_Verbose)
            printf("%s: Audio format: Integral PCM\n", g_Filename);

        /* Checking if the bits per sample are correct */
        if (header.bitsPerSample != 16 && header.bitsPerSample != 24 && header.bitsPerSample != 32)
            return 0;

        if (g_Verbose)
            printf("%s: Bits per sample: %d\n", g_Filename, header.bitsPerSample);

        /* Checking the presence of the optional "fact" chunk */
        fread(&fact, sizeof(fact), 1, f);

        if (!CHECK_MAGIC(fact.chunkId, "fact"))
            fseek(f, -(long)sizeof(fact), SEEK_CUR);
        else if (g_Verbose)
            printf("%s: Fact chunk found\n", g_Filename);
    }
    /* If the format is IEEE float */
    else if (header.audioFormat == 3)
    {
        if (g_Verbose)
            printf("%s: Audio format: Floating IEEE\n", g_Filename);

        /* Checking if the bits per sample are correct */
        if (header.bitsPerSample != 32 && header.bitsPerSample != 64)
            return 0;

        /* The IEEE float specifies that an extension must be present on the header chunk,
         * however, 32-bit floating point WAV exported from Audacity doesn't have it.
         *
         * So I guess it's actually not mandatory ?...
         */

        if (g_Verbose)
            printf("%s: Bits per sample: %d\n", g_Filename, header.bitsPerSample);

        /* Skipping directly to the fact chunk */
        j = 0;
        do
        {
            const size_t l = fread(chunk, 1, 32, f);

            for (i = 0; i < l; i++)
            {
                static const char *target = "fact";

                if (chunk[i] == target[j])
                    j++;
                else
                    j = chunk[i] == target[0] ? 1 : 0;

                if (j == 4)
                {
                    fseek(f, -(l-i+3), SEEK_CUR);
                    goto FACT_FOUND;
                }
            }
        } while (!feof(f));

        /* If no fact chunk has been found */
        fprintf(stderr, "Error: the \"fact\" chunk was not found in file: %s\n", g_Filename);
        return 0;

        FACT_FOUND:

        /* Reading the fact chunk */
        fread(&fact, sizeof(fact), 1, f);

        g_SampleLength = fact.sampleLength;

        /* Checking the presence of the optional "peak" chunk */
        fread(chunk, 1, 4, f);

        if (!CHECK_MAGIC(chunk, "PEAK"))
            fseek(f, -4, SEEK_CUR);
        else
        {
            /* Initializing the peak chunk relative to the number of channels */
            g_PeakChunkLength = sizeof(WavPeak) + sizeof(PeakPos) * g_NumChannels;
            g_PeakChunk = malloc(g_PeakChunkLength);

            memcpy(g_PeakChunk->chunkId, "PEAK", 4);
            fread(g_PeakChunk, g_PeakChunkLength-4, 1, f);

            if (g_Verbose)
                printf("%s: Peak chunk length: %d\n", g_Filename, g_PeakChunkLength);
        }

        if (g_Verbose)
            printf("%s: Samples length: %d\n", g_Filename, g_SampleLength);
    }
    /* Unsupported type */
    else
    {
        fprintf(stderr, "Error: unsupported sample type in file: %s\n", g_Filename);
        return 0;
    }

    /* Skipping to the data chunk (skip the list and peak chunks if present) */
    j = 0;
    do
    {
        const size_t l = fread(chunk, 1, 32, f);

        for (i = 0; i < l; i++)
        {
            static const char *target = "data";

            if (chunk[i] == target[j])
                j++;
            else
                j = chunk[i] == target[0] ? 1 : 0;

            if (j == 4)
            {
                fseek(f, -(l-i+3), SEEK_CUR);
                goto DATA_FOUND;
            }
        }
    } while (!feof(f));

    /* If no data chunk has been found */
    fprintf(stderr, "Error: the \"data\" chunk was not found in file: %s\n", g_Filename);
    return 0;

    DATA_FOUND:

    /* Reading the data chunk */
    fread(&data, sizeof(data), 1, f);

    g_TotalSize = data.chunkSize;

    if (g_Verbose)
    {
        printf("%s: Channels: %d\n", g_Filename, g_NumChannels);
        printf("%s: Sample rate: %d\n", g_Filename, g_SampleRate);
        printf("%s: Raw byte rate: %d\n", g_Filename, g_ByteRate);
        printf("%s: Input size: %d\n", g_Filename, g_TotalSize);
    }

    return 1;
}

/* Write the WAV header to a file */
static inline void writeWavHeader(FILE *f)
{
    WavHeader header = {0};
    WavFact fact = {0};
    WavData data = {0};

    if (g_Verbose)
        printf("%s: Writing header...\n", g_Filename, header.bitsPerSample);

    /* Setting the WAV header */
    SET_MAGIC(header.chunkId, "RIFF");
    header.chunkSize = (g_TotalSize * 2) + sizeof(WavHeader);
    SET_MAGIC(header.format, "WAVE");

    SET_MAGIC(header.subChunk1Id, "fmt ");
    header.subChunk1Size    = 16;
    header.audioFormat      = g_AudioFormat;
    header.numChannels      = g_NumChannels;
    header.sampleRate       = g_SampleRate * 2;
    header.byteRate         = g_ByteRate * 2;
    header.blockAlign       = g_NumChannels * 2;
    header.bitsPerSample    = g_BitsPerSample;

    fwrite(&header, sizeof(WavHeader), 1, f);

    /* Setting the WAV fact chunk */
    if (g_AudioFormat != 1)
    {
        SET_MAGIC(fact.chunkId, "fact");
        fact.chunkSize = 4;
        fact.sampleLength = g_SampleLength * 2;

        fwrite(&fact, sizeof(WavFact), 1, f);
    }

    /* Setting the WAV peak chunk */
    if (g_PeakChunk != NULL)
        fwrite(g_PeakChunk, g_PeakChunkLength, 1, f);

    /* Setting the WAV data chunk */
    SET_MAGIC(data.chunkId, "data");
    data.chunkSize = g_TotalSize * 2;

    if (g_Verbose)
        printf("%s: Output size: %d\n", g_Filename, data.chunkSize);

    fwrite(&data, sizeof(WavData), 1, f);
}

/* Processes the sampling for WAV PCM 16 bits */
static inline void processPCM16bits(void *inBuf, void *outBuf)
{
    int16_t *inPtr = (int16_t*) inBuf, *outPtr = (int16_t*) outBuf, min, max, *sample, *sampleHistory;
    int l = g_NumChannels * sizeof(int16_t);
    register size_t i, c;

    sample = malloc(l);
    sampleHistory = malloc(l);

    /* Proceed to initialize the sample history with zeros or else the algorithm will not work */
    memset(sampleHistory, 0, l);

    for (i = 0; i < g_TotalSize; i += l)
    {
        for (c = 0; c < g_NumChannels; c++)
        {
            sample[c] = *inPtr++;

            min = MIN(sample[c], sampleHistory[c]);
            max = MAX(sample[c], sampleHistory[c]);

            /* Calculate the average of the previous and current sample */
            *outPtr++ = min + ((max - min) / 2);
        }

        for (c = 0; c < g_NumChannels; c++)
            sampleHistory[c] = *outPtr++ = sample[c];
    }

    free(sampleHistory);
    free(sample);
}

/* Processes the sampling for WAV PCM 24 bits */
static inline void processPCM24bits(void *inBuf, void *outBuf)
{
    int24 *inPtr = (int24*) inBuf, *outPtr = (int24*) outBuf, *sample, *sampleHistory;
    int min, max, l = g_NumChannels * sizeof(int24);
    register size_t i, c;

    sample = malloc(l);
    sampleHistory = malloc(l);

    /* Proceed to initialize the sample history with zeros or else the algorithm will not work */
    memset(sampleHistory, 0, l);

    for (i = 0; i < g_TotalSize; i += l)
    {
        for (c = 0; c < g_NumChannels; c++)
        {
            sample[c] = *inPtr++;

            min = min24(sample[c], sampleHistory[c]);
            max = max24(sample[c], sampleHistory[c]);

            /* Calculate the average of the previous and current sample */
            *outPtr++ = toInt24(min + ((max - min) / 2));
        }

        for (c = 0; c < g_NumChannels; c++)
            sampleHistory[c] = *outPtr++ = sample[c];
    }

    free(sampleHistory);
    free(sample);
}

/* Processes the sampling for WAV PCM 32 bits */
static inline void processPCM32bits(void *inBuf, void *outBuf)
{
    int32_t *inPtr = (int32_t*) inBuf, *outPtr = (int32_t*) outBuf, min, max, *sample, *sampleHistory;
    int l = g_NumChannels * sizeof(int32_t);
    register size_t i, c;

    sample = malloc(l);
    sampleHistory = malloc(l);

    /* Proceed to initialize the sample history with zeros or else the algorithm will not work */
    memset(sampleHistory, 0, l);

    for (i = 0; i < g_TotalSize; i += l)
    {
        for (c = 0; c < g_NumChannels; c++)
        {
            sample[c] = *inPtr++;

            min = MIN(sample[c], sampleHistory[c]);
            max = MAX(sample[c], sampleHistory[c]);

            /* Calculate the average of the previous and current sample */
            *outPtr++ = min + ((max - min) / 2);
        }

        for (c = 0; c < g_NumChannels; c++)
            sampleHistory[c] = *outPtr++ = sample[c];
    }

    free(sampleHistory);
    free(sample);
}

/* Processes the sampling for WAV IEEE Float 32 bits */
static inline void processFloat32bits(void *inBuf, void *outBuf)
{
    float *inPtr = (float*) inBuf, *outPtr = (float*) outBuf, min, max, *sample, *sampleHistory;
    int l = g_NumChannels * sizeof(float);
    register size_t i, c;

    sample = malloc(l);
    sampleHistory = malloc(l);

    /* Proceed to initialize the sample history with zeros or else the algorithm will not work */
    memset(sampleHistory, 0, l);

    for (i = 0; i < g_TotalSize; i += l)
    {
        for (c = 0; c < g_NumChannels; c++)
        {
            sample[c] = *inPtr++;

            min = MIN(sample[c], sampleHistory[c]);
            max = MAX(sample[c], sampleHistory[c]);

            /* Calculate the average of the previous and current sample */
            *outPtr++ = min + ((max - min) / 2.0f);
        }

        for (c = 0; c < g_NumChannels; c++)
            sampleHistory[c] = *outPtr++ = sample[c];
    }

    free(sampleHistory);
    free(sample);
}

/* Processes the sampling for WAV IEEE Float 64 bits */
static inline void processFloat64bits(void *inBuf, void *outBuf)
{
    double *inPtr = (double*) inBuf, *outPtr = (double*) outBuf, min, max, *sample, *sampleHistory;
    int l = g_NumChannels * sizeof(double);
    register size_t i, c;

    sample = malloc(l);
    sampleHistory = malloc(l);

    /* Proceed to initialize the sample history with zeros or else the algorithm will not work */
    memset(sampleHistory, 0, l);

    for (i = 0; i < g_TotalSize; i += l)
    {
        for (c = 0; c < g_NumChannels; c++)
        {
            sample[c] = *inPtr++;

            min = MIN(sample[c], sampleHistory[c]);
            max = MAX(sample[c], sampleHistory[c]);

            /* Calculate the average of the previous and current sample */
            *outPtr++ = min + ((max - min) / 2.0f);
        }

        for (c = 0; c < g_NumChannels; c++)
            sampleHistory[c] = *outPtr++ = sample[c];
    }

    free(sampleHistory);
    free(sample);
}

static void trimWavExtension(char *filename)
{
    const size_t len = strlen(filename);
    const char *ext;
    if (len < 4)
        return;

    ext = &filename[len - 4];
    if (strcmp(ext, ".wav") == 0)
        filename[len - 4] = '\0';
}

static void displayHelp(const char *prg)
{
    printf("Usage: %s (options) (input wave 1) [(...) (input wav n)]\n\nOptions:\n  -o : Output file or output directory depending on the input.\n  -v : Enable verbose output for diagnostics.\n", prg);
}

int main(int argc, char **argv)
{
    FILE *in, *out;
    void *inBuf, *outBuf;
    char *output = NULL, isDir = 0;
    register size_t i = 1;

    if (argc < 2)
    {
        displayHelp(argv[0]);
        return 0;
    }

    /* Handling options */
    for (; i < argc; i++)
    {
        if (argv[i][0] == '-')
        {
            switch (argv[i][1])
            {
                case '?':
                case 'h':
                    displayHelp(argv[0]);
                    return 0;
                case 'o':
                    i++;
                    if (argc > i+2)
                    {
                        /* If multiple input follows, treat the out as a directory */
                        isDir = 1;
                    }
                    if (argc < i+1)
                    {
                        fputs("Error: Incomplete command!\n", stderr);
                        displayHelp(argv[0]);
                        return 1;
                    }
                    output = argv[i];

                    /* Check the validity of the path */
#ifdef _WIN32
                    if (!isDir && output[strlen(output) - 1] == '\\')
#else
                    if (!isDir && output[strlen(output) - 1] == '/')
#endif
                    {
                        fputs("Error: The output path must not be a directory!\n", stderr);
                        return 1;
                    }
                    break;
                case 'v':
                    g_Verbose = 1;
                    break;
                case '-':
                    i++;
                    goto END_OF_OPTIONS;
                default:
                    fprintf(stderr, "Error: Unrecognized option: '%c'\n", argv[1][1]);
                    displayHelp(argv[0]);
                    return 1;
            }
        }
        else
            goto END_OF_OPTIONS;
    }

    END_OF_OPTIONS:

    /* Processing each file */
    for (; i < argc; i++)
    {
        /* Save the current filename */
        g_Filename = argv[i];

        /* Opening the input file */
        if ((in = fopen(g_Filename, "rb")) == NULL)
        {
            fprintf(stderr, "Error: Can't open the input file: %s\n", g_Filename);
            continue;
        }

        if (g_Verbose)
            printf("%s: Parsing header...\n", g_Filename);

        if (!parseWavHeader(in))
        {
            fprintf(stderr, "Error: Invalid WAV file: %s\n", g_Filename);
            fclose(in);
            continue;
        }

        /* When the output file is specified */
        if (output)
        {
            if (isDir)
            {
                char *const path = malloc(strlen(output) + strlen(g_Filename) + 2);
                sprintf(path, "%s/%s", output, g_Filename);
                if ((out = fopen(path, "wb")) == NULL)
                {
                    fprintf(stderr, "Error: Can't create the output file: %s\n", path);
                    fclose(in);
                    free(path);
                    continue;
                }
                free(path);
            }
            else
            {
                if ((out = fopen(output, "wb")) == NULL)
                {
                    fprintf(stderr, "Error: Can't create the output file: %s\n", output);
                    fclose(in);
                    continue;
                }
            }
        }
        /* When the output file is not specified */
        else
        {
            char *const path = malloc(strlen(g_Filename) + 13);
            strcpy(path, g_Filename);
            trimWavExtension(path);
            if ((out = fopen(strcat(path, "_doubled.wav"), "wb")) == NULL)
            {
                fprintf(stderr, "Error: Can't create the output file: %s\n", path);
                fclose(in);
                free(path);
                continue;
            }
            free(path);
        }

        inBuf  = malloc(g_TotalSize);
        outBuf = malloc(g_TotalSize * 2);

        fread(inBuf, 1, g_TotalSize, in);
        fclose(in);

        if (g_Verbose)
            printf("%s: Interpolating to (%d Hz)...\n", g_Filename, g_SampleRate * 2);
        else
            printf("Interpolating %s (%d Hz) to (%d Hz)...\n", g_Filename, g_SampleRate, g_SampleRate * 2);

        /* Processing sampling */
        if (g_AudioFormat == 1)
        {
            if (g_BitsPerSample == 16)      processPCM16bits(inBuf, outBuf);
            else if (g_BitsPerSample == 24) processPCM24bits(inBuf, outBuf);
            else                            processPCM32bits(inBuf, outBuf);
        }
        else
        {
            if (g_BitsPerSample == 32)      processFloat32bits(inBuf, outBuf);
            else                            processFloat64bits(inBuf, outBuf);
        }

        writeWavHeader(out);

        fwrite(outBuf, 1, g_TotalSize * 2, out);
        fclose(out);

        if (g_PeakChunk != NULL)
        {
            free(g_PeakChunk);
            g_PeakChunk = NULL;
        }

        free(inBuf);
        free(outBuf);
    }

    return 0;
}
