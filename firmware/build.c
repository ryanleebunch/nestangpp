// Shown on the title screen. The Makefile compiles this file again for every build, and gives the tag:
// build number from build_number.txt, git commit, and "+" if the source has changes that are not committed.
#ifndef BUILD_TAG
#define BUILD_TAG "unnumbered"
#endif

const char build_date[] = __DATE__;
const char build_tag[] = BUILD_TAG;
