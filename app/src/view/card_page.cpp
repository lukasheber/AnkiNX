#include "view/card_page.hpp"

#include <borealis.hpp>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include "util/audio.hpp"
#include "util/card_document.hpp"
#include "view/card_view.hpp"

const std::string& CardPage::runtime()
{
    static const std::string code = [] {
        std::ifstream in(BRLS_ASSET("script/runtime.js"), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }();
    return code;
}

CardPage::CardPage(CardView* view, std::string css, std::string mediaDir)
    : view(view)
    , css(std::move(css))
    , mediaDir(std::move(mediaDir))
{
    CardScript::Host host;
    // The page's layout questions are answered by laying it out as it is drawn.
    host.layout = [this](const std::string& body, const std::string& page, const std::string& added, bool variables) {
        return this->view->measure(card_document::build(body, this->css + "\n" + added, page), variables);
    };
    host.viewport = [this] {
        return CardScript::Viewport { this->view->cssWidth(), this->view->cssHeight(), this->view->cssScroll(),
                                      this->view->pixelRatio() };
    };
    host.scrollTo = [this](float y) { this->view->scrollToCss(y); };
    script        = std::make_unique<CardScript>(runtime(), this->mediaDir, std::move(host));
    view->setOnElementTap([this](int serial, float x, float y) {
        bool handled = script->tap(serial, x, y);
        afterScript();
        return handled;
    });
}

CardPage::~CardPage() { *alive = false; }

void CardPage::show(const std::string& question, const std::string& answer, const std::string& bodyClass)
{
    auto start = std::chrono::steady_clock::now();
    script->show(false, question, bodyClass);
    script->takeCommands(); // (its sounds, for one: only the answer is shown)
    script->show(true, answer, bodyClass);
    brls::Logger::info("card scripts: {} ms (preview)",
                       std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    draw(false);
    afterScript();
}

void CardPage::draw(bool keepScroll)
{
    std::string body = script->html();
    page             = script->pageTags();
    scriptCss        = script->extraCss();
    view->setHtml(card_document::build(body, css + "\n" + scriptCss, page), keepScroll);
}

// (As ReviewerActivity::revealHint: the page's elements are the card's.)
void CardPage::revealHint(const std::string& id)
{
    script->eval(card_document::revealHintCode(id));
    afterScript();
}

// After the page ran (a tap, a timer, a hint): show its changes, wait for its
// next timer, and do what it asked. (Anki's pycmd("ans") and ("ease1") have
// nothing to do here; a text field stays as it is.)
void CardPage::afterScript()
{
    if (script->dirty() || script->pageTags() != page || script->extraCss() != scriptCss)
        draw(true);
    int ms = script->nextTimer(), generation = ++timer;
    if (ms >= 0)
        brls::delay(ms, [this, token = alive, generation] {
            if (!*token || generation != timer)
                return;
            script->runTimers();
            afterScript();
        });
    // Next frame: this can run inside the card view's tap handling.
    for (const std::string& command : script->takeCommands())
        brls::sync([this, token = alive, command] {
            if (!*token)
                return;
            if (command.rfind("link:", 0) == 0)
            {
                if (command.rfind("link:anki-hint:", 0) == 0)
                    revealHint(command.substr(15));
                else if (onLink)
                    onLink(command.substr(5));
            }
            else if (command.rfind("alert:", 0) == 0)
                brls::Application::notify(command.substr(6));
            else if (command.rfind("play:", 0) == 0)
            {
                // "play:<number>:<file>": the page is told when it stops
                size_t colon = command.find(':', 5);
                if (colon == std::string::npos)
                    return;
                int play = std::atoi(command.c_str() + 5);
                audio::play({ mediaDir + "/" + command.substr(colon + 1) }, [this, token, play](bool atEnd) {
                    brls::sync([this, token, play, atEnd] {
                        if (!*token)
                            return;
                        script->played(play, atEnd);
                        afterScript();
                    });
                });
            }
            else if (command == "stop")
                audio::stop();
        });
}
