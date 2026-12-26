# ---------------------------------------------------------------------------
# ValidateTestMedia
#
# Run by CTest as the `fixture_validation` test. Confirms with ffprobe that the
# generated fixtures actually contain what the integration tests assume, so a
# change in FFmpeg's defaults is reported here rather than as a mysterious
# failure inside a decoder test.
#
# Invoked as:
#   cmake -DFFPROBE=... -DMEDIA_DIR=... -P ValidateTestMedia.cmake
# ---------------------------------------------------------------------------

if(NOT FFPROBE OR NOT MEDIA_DIR)
    message(FATAL_ERROR "FFPROBE and MEDIA_DIR must both be provided")
endif()

# Queries one ffprobe field and compares it against the expected value.
function(expect_field file stream_selector field expected)
    execute_process(
        COMMAND "${FFPROBE}" -v error
                -select_streams ${stream_selector}
                -show_entries ${field}
                -of default=noprint_wrappers=1:nokey=1
                "${file}"
        OUTPUT_VARIABLE actual
        ERROR_VARIABLE probe_error
        RESULT_VARIABLE probe_result
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )

    if(NOT probe_result EQUAL 0)
        message(FATAL_ERROR "ffprobe failed on ${file}: ${probe_error}")
    endif()

    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR
            "${file}: ${field} is '${actual}', expected '${expected}'")
    endif()

    message(STATUS "  ${field} = ${actual}")
endfunction()

function(expect_decoded_frames file expected)
    execute_process(
        COMMAND "${FFPROBE}" -v error -select_streams v:0 -count_frames
                -show_entries stream=nb_read_frames
                -of default=noprint_wrappers=1:nokey=1 "${file}"
        OUTPUT_VARIABLE actual RESULT_VARIABLE probe_result
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT probe_result EQUAL 0 OR NOT actual STREQUAL expected)
        message(FATAL_ERROR "${file}: decoded '${actual}' frames, expected '${expected}'")
    endif()
endfunction()

# --- Lossless fixture: FFV1 + PCM in Matroska ------------------------------
set(lossless "${MEDIA_DIR}/atk_fixture_48f.mkv")
if(NOT EXISTS "${lossless}")
    message(FATAL_ERROR "Missing fixture: ${lossless}")
endif()

message(STATUS "Validating ${lossless}")
expect_field("${lossless}" "v:0" "stream=codec_name" "ffv1")
expect_field("${lossless}" "v:0" "stream=width"      "640")
expect_field("${lossless}" "v:0" "stream=height"     "360")
expect_field("${lossless}" "v:0" "stream=r_frame_rate" "24/1")
expect_field("${lossless}" "a:0" "stream=codec_name" "pcm_s16le")
expect_field("${lossless}" "a:0" "stream=sample_rate" "48000")

# 48 frames is the number the frame-stepping and seek tests count on.
execute_process(
    COMMAND "${FFPROBE}" -v error -select_streams v:0
            -count_frames -show_entries stream=nb_read_frames
            -of default=noprint_wrappers=1:nokey=1
            "${lossless}"
    OUTPUT_VARIABLE frame_count
    RESULT_VARIABLE count_result
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT count_result EQUAL 0)
    message(FATAL_ERROR "ffprobe could not count frames in ${lossless}")
endif()
if(NOT frame_count STREQUAL "48")
    message(FATAL_ERROR
        "${lossless} contains ${frame_count} video frames, expected 48")
endif()
message(STATUS "  decoded frame count = ${frame_count}")

# --- Lossy fixture: MPEG-4 Part 2 + AAC in MP4 -----------------------------
set(lossy "${MEDIA_DIR}/atk_fixture_48f.mp4")
if(NOT EXISTS "${lossy}")
    message(FATAL_ERROR "Missing fixture: ${lossy}")
endif()

message(STATUS "Validating ${lossy}")
expect_field("${lossy}" "v:0" "stream=codec_name" "mpeg4")
expect_field("${lossy}" "v:0" "stream=width"      "640")
expect_field("${lossy}" "v:0" "stream=height"     "360")
expect_field("${lossy}" "a:0" "stream=codec_name" "aac")

message(STATUS "Test media fixtures validated")

set(sync "${MEDIA_DIR}/atk_sync_10s.mkv")
if(NOT EXISTS "${sync}")
    message(FATAL_ERROR "Missing fixture: ${sync}")
endif()
message(STATUS "Validating ${sync}")
expect_field("${sync}" "v:0" "stream=width" "1920")
expect_field("${sync}" "v:0" "stream=height" "1080")
expect_field("${sync}" "v:0" "stream=r_frame_rate" "24/1")
expect_field("${sync}" "a:0" "stream=sample_rate" "48000")

set(compare30 "${MEDIA_DIR}/atk_compare_30fps.mkv")
set(compare60 "${MEDIA_DIR}/atk_compare_5994fps.mkv")
foreach(compare_fixture IN ITEMS "${compare30}" "${compare60}")
    if(NOT EXISTS "${compare_fixture}")
        message(FATAL_ERROR "Missing fixture: ${compare_fixture}")
    endif()
endforeach()
expect_field("${compare30}" "v:0" "stream=r_frame_rate" "30/1")
expect_field("${compare30}" "a:0" "stream=sample_rate" "44100")
# Matroska stores these timestamps on a millisecond time base, so ffprobe
# reports the rational reconstructed from the real presentation timestamps.
# It is intentionally close to, but not falsely asserted as, an exact 60 fps.
expect_field("${compare60}" "v:0" "stream=r_frame_rate" "19001/317")
set(external32 "${MEDIA_DIR}/atk_external_32k.wav")
expect_field("${external32}" "a:0" "stream=sample_rate" "32000")
set(export120 "${MEDIA_DIR}/atk_export_120f.mkv")
set(export23976 "${MEDIA_DIR}/atk_export_23976_120f.mkv")
expect_field("${export120}" "v:0" "stream=r_frame_rate" "24/1")
expect_decoded_frames("${export120}" "120")
expect_field("${export23976}" "v:0" "stream=avg_frame_rate" "24000/1001")
expect_decoded_frames("${export23976}" "120")

set(longgop "${MEDIA_DIR}/atk_longgop_96f.mp4")
expect_decoded_frames("${longgop}" "96")
set(aaclonggop "${MEDIA_DIR}/atk_aac_longgop_336f.mp4")
expect_decoded_frames("${aaclonggop}" "336")
expect_field("${aaclonggop}" "v:0" "stream=r_frame_rate" "24/1")
expect_field("${aaclonggop}" "a:0" "stream=codec_name" "aac")
expect_field("${aaclonggop}" "a:0" "stream=sample_rate" "48000")

# --- Still images -----------------------------------------------------------
# One picture each; the decoder synthesizes the held extent, so only codec and
# size are properties of the file.
function(expect_still file codec width height)
    if(NOT EXISTS "${file}")
        message(FATAL_ERROR "Missing fixture: ${file}")
    endif()
    message(STATUS "Validating ${file}")
    expect_field("${file}" "v:0" "stream=codec_name" "${codec}")
    expect_field("${file}" "v:0" "stream=width" "${width}")
    expect_field("${file}" "v:0" "stream=height" "${height}")
    expect_decoded_frames("${file}" "1")
endfunction()
expect_still("${MEDIA_DIR}/atk_still_320x180.png" "png" "320" "180")
expect_still("${MEDIA_DIR}/atk_still_64x36.png" "png" "64" "36")
expect_still("${MEDIA_DIR}/atk_still_320x180.jpg" "mjpeg" "320" "180")
expect_still("${MEDIA_DIR}/atk_still_alpha_64x36.png" "png" "64" "36")
expect_field("${MEDIA_DIR}/atk_still_alpha_64x36.png" "v:0" "stream=pix_fmt" "rgba")
if(HAS_EXR)
    expect_still("${MEDIA_DIR}/atk_still_320x180.exr" "exr" "320" "180")
endif()
