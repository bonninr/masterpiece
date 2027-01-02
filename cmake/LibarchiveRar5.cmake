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
# A stored file (one RAR could not make smaller, as most PNG images) counts its
# bytes in last_unstore_ptr, so the end-of-file handling never saw it end, and
# the guard above called it truncated (#1880). Its last byte read now ends the
# file as it does a compressed one's, checksum compared, and the end it reports
# is the file's own (it reported 0, refused as "out-of-order sparse blocks").
#
# An empty file of a solid archive has no compressed block: the read took the
# next file's header for one and failed there. It now ends at once.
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

set(stored "rar5->cstate.last_unstore_ptr == rar5->file.unpacked_size")
string(FIND "${contents}" "${stored}" found)
if(found EQUAL -1)
  set(end "(rar5->file.bytes_remaining == 0 &&[ \t\r\n]+)rar5->cstate.last_write_ptr == rar5->file.unpacked_size\\)")
  if(NOT contents MATCHES "${end}")
    message(FATAL_ERROR "The RAR5 stored-file fix does not fit ${source}")
  endif()
  string(REGEX REPLACE "${end}"
         "\\1(rar5->cstate.last_write_ptr == rar5->file.unpacked_size ||\n\t\t\t(ret == ARCHIVE_EOF && rar5->cstate.method == 0 &&\n\t\t\t${stored})))"
         contents "${contents}")
  set(eof "(rar5->file.eof == 1\\) {[^}]*\\*offset = )rar5->cstate.last_write_ptr;")
  if(NOT contents MATCHES "${eof}")
    message(FATAL_ERROR "The RAR5 stored-file end does not fit ${source}")
  endif()
  string(REGEX REPLACE "${eof}"
         "\\1rar5->cstate.method == 0 ?\n\t\t\t    rar5->cstate.last_unstore_ptr : rar5->cstate.last_write_ptr;"
         contents "${contents}")
endif()

set(empty "rar5->file.bytes_remaining == 0 && rar5->file.unpacked_size == 0")
string(FIND "${contents}" "${empty}" found)
if(found EQUAL -1)
  if(NOT contents MATCHES "\tret = do_unpack\\(a, rar5, buff, size, offset\\);")
    message(FATAL_ERROR "The RAR5 empty-file fix does not fit ${source}")
  endif()
  string(REGEX REPLACE "(\tret = do_unpack\\(a, rar5, buff, size, offset\\);)"
         "\tif(${empty} &&\n\t    rar5->generic.split_after == 0) {\n\t\tif(offset)\n\t\t\t*offset = 0;\n\t\trar5->file.eof = 1;\n\t\treturn ARCHIVE_EOF;\n\t}\n\n\\1"
         contents "${contents}")
endif()

file(WRITE "${source}" "${contents}")
