#include "include/cef_app.h"

int main(int argc, char **argv) {
  return CefExecuteProcess(CefMainArgs(argc, argv), nullptr, nullptr);
}
