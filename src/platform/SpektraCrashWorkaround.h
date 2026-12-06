#pragma once

// Spektrafilm 0.5 compiles its Metal pipelines through an async binary-archive
// path that faults inside the AGX shader compiler (SIGSEGV while copying a
// Metal completion block). The plugin turns that path off when
// SPEKTRAFILM_PIPELINE_CACHE is "0", but it only reads the variable while
// creating an instance, so a crash has to be recorded and the process started
// again before the workaround can take effect.

// Remembers a previously caught crash, puts SPEKTRAFILM_PIPELINE_CACHE=0 in the
// environment when one was recorded, and arms the handler that catches the next
// one. Call once from main, before plugins are loaded. argv is kept so the
// handler can re-exec this process.
void installSpektrafilmCrashWorkaround(int argc, char **argv);

// True only in the process that was re-exec'd because the handler just caught
// the pipeline-cache crash. The host uses it to say so in the status bar.
bool spektrafilmPipelineCacheJustRecovered();
