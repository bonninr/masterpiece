# libarchive 3.8.10 and 3.8.11 never compare the checksum of a file that a
# RAR 4 archive stores without compression: the reader answers "end of file"
# as soon as the last byte is out, and the comparison comes after that. A
# damaged file is then read as a sound one, and an organ installs or plays
# with it. The comparison is made where the end is answered. Only for an
# archive in one volume, read from its first byte: the checksum of a file
# split over volumes is not known whole here.
#
# Run again, the script changes nothing.
set(source "${SOURCE_DIR}/libarchive/archive_read_support_format_rar.c")
file(READ "${source}" contents)

set(marker "Stored file CRC error")
string(FIND "${contents}" "${marker}" done)
if(done EQUAL -1)
  set(anchor "  if (rar->entry_eof || rar->offset_seek >= rar->unp_size) {\n")
  string(FIND "${contents}" "${anchor}" first)
  string(FIND "${contents}" "${anchor}" last REVERSE)
  if(first EQUAL -1 OR NOT first EQUAL last)
    message(FATAL_ERROR "The RAR stored-file checksum fix does not fit ${source}")
  endif()
  string(REPLACE "${anchor}"
    "${anchor}    if (!rar->entry_eof && rar->compression_method == COMPRESS_METHOD_STORE &&\n        !(rar->main_flags & MHD_VOLUME) && rar->offset == rar->offset_seek &&\n        rar->file_crc != rar->crc_calculated) {\n      archive_set_error(&a->archive, ARCHIVE_ERRNO_FILE_FORMAT,\n                        \"${marker}\");\n      return (ARCHIVE_FAILED);\n    }\n"
    contents "${contents}")
  file(WRITE "${source}" "${contents}")
endif()
