#pragma once

#include "gfx/GlTexture.h"
#include "services/UpdateDownload.h"
#include "services/Workspace.h"

#include <string>

// Forward-declared so this header does not pull in GLFW/OpenGL.
struct GLFWwindow;
class DocumentManager;
class ExportManager;
class ColorSpaceManager;
class NodeGraphManager;
class ParamEditManager;
class UpdateManager;

// Composition root: the running host's state plus the window and the preview
// texture, which only the interface draws. Commands and services take a
// ManagerSession, so they cannot reach either one. Manager pointers are set by
// RunApp from Bootstrap; they are non-owning.
struct App : Workspace {
  GLFWwindow *window = nullptr;
  GlTexture previewTexture;
  DocumentManager *documents = nullptr;
  ExportManager *exports = nullptr;
  ColorSpaceManager *colorSpaces = nullptr;
  NodeGraphManager *nodeGraph = nullptr;
  ParamEditManager *paramEdits = nullptr;
  UpdateManager *updateManager = nullptr;

  // The "Update Available" modal and the download it can start. The announced
  // tag makes one release show the modal once per run. A ready update closes the
  // loop after cleanup, which then starts the new version.
  UpdateDownload updateDownload;
  std::string announcedUpdateTag;
  bool showUpdateModal = false;
  bool updateModalOpen = false;
  bool updateReadyPrompted = false;
  bool restartRequested = false;
};
