/* Reads and sets the precision-touchpad settings that could change what a two-finger swipe sends
 * (findings #139): the scroll direction (Settings > Bluetooth & devices > Touchpad > Scrolling
 * direction) through SPI_GETTOUCHPADPARAMETERS / SPI_SETTOUCHPADPARAMETERS (Windows 11), and the
 * wheel's lines per notch (SPI_SETWHEELSCROLLLINES). Changes are sent to the session
 * (SPIF_SENDCHANGE) and not written to the profile, so a logoff restores them; set them back anyway.
 * Usage: tp-settings.exe [reverse 0|1] [lines N]
 * Build: x86_64-w64-mingw32-clang -O2 tp-settings.c -o tp-settings.exe */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define SPI_GETTOUCHPADPARAMETERS 0x00AE
#define SPI_SETTOUCHPADPARAMETERS 0x00AF

typedef struct
{
    UINT versionNumber;
    UINT maxSupportedContacts;
    UINT legacyTouchpadFeatures;
    UINT touchpadPresent : 1, legacyTouchpadPresent : 1, externalMousePresent : 1, touchpadEnabled : 1,
         touchpadActive : 1, feedbackSupported : 1, clickForceSupported : 1, Reserved1 : 25;
    UINT allowActiveWhenMousePresent : 1, feedbackEnabled : 1, tapEnabled : 1, tapAndDragEnabled : 1,
         twoFingerTapEnabled : 1, rightClickZoneEnabled : 1, mouseAccelSettingHonored : 1, panEnabled : 1,
         zoomEnabled : 1, scrollDirectionReversed : 1, Reserved2 : 22;
    UINT sensitivityLevel;
    UINT cursorSpeed;
    UINT feedbackIntensity;
    UINT clickForceSensitivity;
    UINT rightClickZoneWidth;
    UINT rightClickZoneHeight;
} TOUCHPAD_PARAMETERS_V1;

static void show( void )
{
    TOUCHPAD_PARAMETERS_V1 p = { 1 };
    UINT lines = 0;
    if (!SystemParametersInfoW( SPI_GETTOUCHPADPARAMETERS, sizeof(p), &p, 0 ))
        printf( "SPI_GETTOUCHPADPARAMETERS failed %lu\n", GetLastError() );
    else
        printf( "touchpad present %u enabled %u active %u, contacts %u, pan %u zoom %u, scroll reversed %u, "
                "sensitivity %u, cursor speed %u, taps %u\n", p.touchpadPresent, p.touchpadEnabled,
                p.touchpadActive, p.maxSupportedContacts, p.panEnabled, p.zoomEnabled,
                p.scrollDirectionReversed, p.sensitivityLevel, p.cursorSpeed, p.tapEnabled );
    SystemParametersInfoW( SPI_GETWHEELSCROLLLINES, 0, &lines, 0 );
    printf( "wheel scroll lines %u\n", lines );
}

int main( int argc, char **argv )
{
    int i;
    for (i = 1; i + 1 < argc; i += 2)
    {
        if (!strcmp( argv[i], "reverse" ))
        {
            TOUCHPAD_PARAMETERS_V1 p = { 1 };
            SystemParametersInfoW( SPI_GETTOUCHPADPARAMETERS, sizeof(p), &p, 0 );
            p.scrollDirectionReversed = atoi( argv[i + 1] ) != 0;
            if (!SystemParametersInfoW( SPI_SETTOUCHPADPARAMETERS, sizeof(p), &p, SPIF_SENDCHANGE ))
                printf( "SPI_SETTOUCHPADPARAMETERS failed %lu\n", GetLastError() );
        }
        else if (!strcmp( argv[i], "lines" ))
        {
            if (!SystemParametersInfoW( SPI_SETWHEELSCROLLLINES, atoi( argv[i + 1] ), NULL, SPIF_SENDCHANGE ))
                printf( "SPI_SETWHEELSCROLLLINES failed %lu\n", GetLastError() );
        }
    }
    show();
    return 0;
}
