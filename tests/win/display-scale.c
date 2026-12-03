/* Each display's scale as Windows' Settings app shows and sets it ("Scale" under Display), as
 * opposed to the older custom scaling (LogPixels), which applies one DPI to every display and mode.
 * Settings uses DisplayConfigGetDeviceInfo/DisplayConfigSetDeviceInfo with request types -3 (get)
 * and -4 (set), which are undocumented; their layout here is the one public tools describe: the
 * scale is a step relative to the display's recommended one, in this list of percentages.
 * Usage: display-scale.exe [percent]   (sets every active display to that scale, if given)
 * Build: x86_64-w64-mingw32-clang -O2 display-scale.c -o display-scale.exe -luser32 */
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

static const int scales[] = {100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500};

struct get_scale
{
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    int min_rel, cur_rel, max_rel;
};

struct set_scale
{
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    int rel;
};

int main( int argc, char **argv )
{
    DISPLAYCONFIG_PATH_INFO paths[16];
    DISPLAYCONFIG_MODE_INFO modes[32];
    UINT32 path_count = 16, mode_count = 32;
    int want = argc > 1 ? atoi( argv[1] ) : 0;

    if (QueryDisplayConfig( QDC_ONLY_ACTIVE_PATHS, &path_count, paths, &mode_count, modes, NULL ))
    {
        printf( "QueryDisplayConfig failed\n" );
        return 1;
    }
    for (UINT32 i = 0; i < path_count; i++)
    {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME name = {.header = {.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
                                                            .size = sizeof(name), .adapterId = paths[i].sourceInfo.adapterId,
                                                            .id = paths[i].sourceInfo.id}};
        struct get_scale get = {.header = {.type = -3, .size = sizeof(get), .adapterId = paths[i].sourceInfo.adapterId,
                                           .id = paths[i].sourceInfo.id}};
        int recommended, current;
        LONG ret;

        DisplayConfigGetDeviceInfo( &name.header );
        if ((ret = DisplayConfigGetDeviceInfo( &get.header )))
        {
            printf( "%ls: get scale failed %ld\n", name.viewGdiDeviceName, ret );
            continue;
        }
        recommended = -get.min_rel;
        current = recommended + get.cur_rel;
        printf( "%ls: scale %d%%, recommended %d%%, allowed %d%%-%d%%\n", name.viewGdiDeviceName, scales[current],
                scales[recommended], scales[0], scales[recommended + get.max_rel] );
        if (want)
        {
            int index = -1;
            for (int j = 0; j < sizeof(scales) / sizeof(scales[0]); j++) if (scales[j] == want) index = j;
            if (index < 0 || index - recommended < get.min_rel || index - recommended > get.max_rel)
            {
                printf( "%d%% is not allowed here\n", want );
                return 1;
            }
            struct set_scale set = {.header = {.type = -4, .size = sizeof(set), .adapterId = paths[i].sourceInfo.adapterId,
                                               .id = paths[i].sourceInfo.id}, .rel = index - recommended};
            ret = DisplayConfigSetDeviceInfo( &set.header );
            DisplayConfigGetDeviceInfo( &get.header );
            printf( "set %d%%: %ld; now %d%%\n", want, ret, scales[recommended + get.cur_rel] );
        }
    }
    return 0;
}
