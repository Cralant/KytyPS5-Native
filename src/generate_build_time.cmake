# kytyBuildTime.h: the time this build ran, in UTC to the minute (builds run in containers without the local zone). Run by the KytyBuildTime
# target on every build; the header is rewritten only when the minute changed, so only buildTime.cpp recompiles.
string(TIMESTAMP KYTY_BUILD_TIME "%Y-%m-%d %H:%M UTC" UTC)
file(WRITE "${OUTPUT_FILE}.tmp" "#define KYTY_BUILD_TIME \"${KYTY_BUILD_TIME}\"\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OUTPUT_FILE}.tmp" "${OUTPUT_FILE}")
file(REMOVE "${OUTPUT_FILE}.tmp")
