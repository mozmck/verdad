#ifndef VERDAD_WEB_REVIEW_DIALOG_H
#define VERDAD_WEB_REVIEW_DIALOG_H

namespace verdad {

class TranslationWorkspace;
class VerdadApp;

/// Reviewing the open translation project in a browser, on a page that the
/// user has on a web server.
namespace web_review {

/// Whether this computer knows the address and the key of the page.
bool isSetUp(VerdadApp& app);

/// Let the user set up the page, choose who reviews on it, and sync.
void openDialog(VerdadApp& app, TranslationWorkspace& workspace);

/// Exchange new work with the page, and say how it went.
void sync(VerdadApp& app, TranslationWorkspace& workspace);

} // namespace web_review
} // namespace verdad

#endif // VERDAD_WEB_REVIEW_DIALOG_H
