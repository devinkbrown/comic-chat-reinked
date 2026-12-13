// Build step: turn the 4x colour paintings into JPEG for the art bundle.
// Their shapes live in separate lossless mask planes, so only colour is
// compressed, about 5x smaller than zlib on raw pixels.
//
//   encode_jpeg LIST    (each line of LIST: "input.bmp<TAB>output.jpg")
#include <QCoreApplication>
#include <QFile>
#include <QImage>
#include <cstdio>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);  // loads the JPEG image plugin
    if (argc != 2) { std::fprintf(stderr, "usage: encode_jpeg LIST\n"); return 2; }
    QFile list(QString::fromLocal8Bit(argv[1]));
    if (!list.open(QIODevice::ReadOnly | QIODevice::Text)) { std::fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
    while (!list.atEnd()) {
        const QStringList pair = QString::fromUtf8(list.readLine()).trimmed().split(u'\t');
        if (pair.size() != 2) continue;
        const QImage image(pair[0]);
        if (image.isNull() || !image.save(pair[1], "JPG", 90)) {
            std::fprintf(stderr, "cannot encode %s\n", qPrintable(pair[0]));
            return 1;
        }
    }
    return 0;
}
