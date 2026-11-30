# libarchive's fix for RAR5's last block (libarchive PR #3361), applied to the
# bundled 3.8.10 and 3.8.11 (#1204). A last compressed block that yields no
# output makes do_unpack() return ARCHIVE_EOF, which both treat as an error, so every
# file read after it was reported damaged. The fix lets EOF through to the
# end-of-file handling, checksums included.
#
# Let through, an EOF that comes before the file's last byte returned OK with
# no data, and archive_read_data() asked again forever: Guilhem's volume 0
# held the load at "reading the file lists" with the processor busy and
# nothing read. Such an EOF now ends the read as truncated data.
#
# Each change is made once; run again, the script changes nothing.
set(source "${SOURCE_DIR}/libarchive/archive_read_support_format_rar5.c")
file(READ "${source}" contents)

set(call "ret = do_unpack\\(a, rar5, buff, size, offset\\);")
if(NOT contents MATCHES "${call}[ \t\r\n]+if\\(ret < ARCHIVE_OK\\) {")
  if(NOT contents MATCHES "${call}[ \t\r\n]+if\\(ret != ARCHIVE_OK\\) {")
    message(FATAL_ERROR "The RAR5 last-block fix does not fit ${source}")
  endif()
  string(REGEX REPLACE "(${call}[ \t\r\n]+)if\\(ret != ARCHIVE_OK\\) {" "\\1if(ret < ARCHIVE_OK) {"
         contents "${contents}")
endif()

set(marker "Truncated RAR5 file data")
if(NOT contents MATCHES "${marker}")
  set(final "(return verify_global_checksums\\(a\\);[ \t\r\n]+}[ \t\r\n]+)return ARCHIVE_OK;")
  if(NOT contents MATCHES "${final}")
    message(FATAL_ERROR "The RAR5 early-EOF guard does not fit ${source}")
  endif()
  string(REGEX REPLACE "${final}"
         "\\1if(ret == ARCHIVE_EOF && (size == NULL || *size == 0)) {\n\t\tarchive_set_error(&a->archive, ARCHIVE_ERRNO_FILE_FORMAT,\n\t\t    \"${marker}\");\n\t\treturn ARCHIVE_FATAL;\n\t}\n\n\treturn ARCHIVE_OK;"
         contents "${contents}")
endif()

file(WRITE "${source}" "${contents}")
