// FFmpeg-Anbindung (im Aufbau)
extern "C" {
#include <libavformat/avformat.h>
}
namespace va::media {
unsigned avformatVersion() { return avformat_version(); }
}
