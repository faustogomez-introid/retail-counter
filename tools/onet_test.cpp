#include <cstdio>
#include <opencv2/dnn.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

/* paths relative to tools/: run from this folder (make run) */
#define PROTOTXT "../models/onet/det3_relu.prototxt"
#define CAFFEMODEL "../models/onet/det3_relu.caffemodel"

static cv::Mat onet_bolb(const cv::Mat &face_rgb, bool transpose) {
  cv::Mat rgb, small;
  cv::cvtColor(face_rgb, rgb, cv::COLOR_BGR2RGB);
  cv::resize(rgb, small, cv::Size(48, 48));
  if (transpose)
    cv::transpose(small, small);
  return cv::dnn::blobFromImage(small, 0.0078125, cv::Size(),
                                cv::Scalar(127.5, 127.5, 127.5), false, false);
}

int main(int argc, char **argv) {
  bool transpose = !(argc > 1 && std::string(argv[1]) == "--no-transpose");

  cv::dnn::Net net = cv::dnn::readNetFromCaffe(PROTOTXT, CAFFEMODEL);
  if (net.empty()) {
    fprintf(stderr, "could not load %s / %s\n", PROTOTXT, CAFFEMODEL);
    return 1;
  }

  cv::Mat face = cv::imread("face.jpg");
  if (face.empty()) {
    fprintf(stderr, "could not read face.jpg\n");
    return 1;
  }
  printf("face: %dx%d, %d channels\n", face.cols, face.rows, face.channels());

  net.setInput(onet_bolb(face, transpose));
  std::vector<cv::Mat> outs;
  std::vector<cv::String> names = {"prob1", "conv6-2", "conv6-3"};
  net.forward(outs, names);

  const float *prob = outs[0].ptr<float>();
  const float *marks = outs[2].ptr<float>();
  printf("transpose: %s, face score: %.3f\n", transpose ? "yes" : "no",
         prob[1]);

  const int scale = 4;
  cv::Mat big;
  cv::resize(face, big, cv::Size(), scale, scale);
  const char *names5[5] = {"left eye", "right eye", "nose", "left mouth",
                           "right mouth"};
  for (int i = 0; i < 5; i++) {
    float x = marks[i] * face.cols;
    float y = marks[i + 5] * face.rows;
    printf("  %-11s  (%5.1f, %5.1f)\n", names5[i], x, y);
    cv::circle(big, cv::Point(x * scale, y * scale), 4, cv::Scalar(0, 0, 255),
               -1);
  }
  const char *out =
      transpose ? "face_onet.jpg" : "face_onet_notr.jpg";
  cv::imwrite(out, big);
  printf("wrote %s\n", out);
  return 0;

  return 0;
}
