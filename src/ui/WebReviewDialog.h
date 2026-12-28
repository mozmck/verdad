#ifndef VERDAD_WEB_REVIEW_DIALOG_H
#define VERDAD_WEB_REVIEW_DIALOG_H

namespace verdad {

class TranslationWorkspace;
class VerdadApp;

/// The page on a web server where people review a translation project in a
/// browser, and through which Verdad exchanges work with others.
namespace web_review {

/// Whether this computer knows the address of the page and may use it.
bool isSetUp(VerdadApp& app);

/// Let the user sign in, put a project on the page or get one, and sync.
void openDialog(VerdadApp& app, TranslationWorkspace& workspace);

/// Exchange new work with the page, and say how it went. Opens the dialog if
/// the user has to sign in first.
void sync(VerdadApp& app, TranslationWorkspace& workspace);

} // namespace web_review
} // namespace verdad

#endif // VERDAD_WEB_REVIEW_DIALOG_H
