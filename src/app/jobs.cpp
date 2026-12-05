#include "jobs.h"
#include "app.h"
#include "frame.h"
#include "shell.h"

namespace {

struct EnumResult final : JobResult {
    int frameId = 0;
    uint32_t navGen = 0;
    HRESULT hr = S_OK;
    std::vector<ItemInfo> items;
    void Apply() override {
        if (Frame* f = App::Get().FindFrame(frameId)) f->OnEnumResult(navGen, hr, items);
    }
};

struct EnumJob final : Job {
    int frameId = 0;
    uint32_t navGen = 0;
    PidlPtr folder;
    bool showHidden = false, fullNames = false;
    void Run() override {
        auto r = std::make_unique<EnumResult>();
        r->frameId = frameId;
        r->navGen = navGen;
        r->hr = shell::Enumerate(folder.get(), showHidden, fullNames, r->items);
        App::Get().Workers().PostResult(std::move(r));
    }
};

struct IconResult final : JobResult {
    int frameId = 0;
    uint32_t gen = 0, uid = 0;
    ImagePtr img;
    bool bin = false;
    void Apply() override {
        if (Frame* f = App::Get().FindFrame(frameId)) f->OnIconResult(gen, uid, std::move(img), bin);
    }
};

struct IconJob final : Job {
    int frameId = 0;
    std::shared_ptr<std::atomic<uint32_t>> token;
    uint32_t gen = 0, uid = 0;
    PidlPtr abs;
    int size = 0;
    bool thumbs = false, link = false, checkBin = false;
    void Run() override {
        if (token->load() != gen) return;   // stale: the frame navigated or changed its view
        auto img = std::make_shared<Image>();
        const bool ok = shell::LoadItemImage(abs.get(), size, thumbs, link, *img);
        auto r = std::make_unique<IconResult>();
        r->frameId = frameId;
        r->gen = gen;
        r->uid = uid;
        r->bin = checkBin && shell::ShowsRecycleBin(abs.get());
        if (ok) r->img = std::move(img);
        App::Get().Workers().PostResult(std::move(r));
    }
};

struct TitleIconResult final : JobResult {
    int frameId = 0;
    uint32_t folderGen = 0;
    ImagePtr img;
    void Apply() override {
        if (Frame* f = App::Get().FindFrame(frameId)) f->OnTitleIconResult(folderGen, std::move(img));
    }
};

struct TitleIconJob final : Job {
    int frameId = 0;
    uint32_t folderGen = 0;
    PidlPtr folder;
    int size = 16;
    void Run() override {
        auto img = std::make_shared<Image>();
        if (!shell::LoadItemImage(folder.get(), size, false, false, *img)) return;
        auto r = std::make_unique<TitleIconResult>();
        r->frameId = frameId;
        r->folderGen = folderGen;
        r->img = std::move(img);
        App::Get().Workers().PostResult(std::move(r));
    }
};

struct InfoTipResult final : JobResult {
    int frameId = 0;
    uint32_t folderGen = 0, uid = 0;
    std::wstring tip;
    void Apply() override {
        if (Frame* f = App::Get().FindFrame(frameId)) f->OnInfoTipResult(folderGen, uid, tip);
    }
};

struct InfoTipJob final : Job {
    int frameId = 0;
    uint32_t folderGen = 0, uid = 0;
    PidlPtr abs;
    void Run() override {
        auto r = std::make_unique<InfoTipResult>();
        r->frameId = frameId;
        r->folderGen = folderGen;
        r->uid = uid;
        r->tip = shell::InfoTip(abs.get());
        App::Get().Workers().PostResult(std::move(r));
    }
};

struct FnJob final : Job {
    std::function<void()> fn;
    void Run() override { if (fn) fn(); }
};

struct FnResult final : JobResult {
    std::function<void()> fn;
    void Apply() override { if (fn) fn(); }
};

} // namespace

void RunOnWorker(std::function<void()> fn, bool urgent) {
    auto j = std::make_unique<FnJob>();
    j->fn = std::move(fn);
    App::Get().Workers().Post(std::move(j), urgent);
}

void RunOnUi(std::function<void()> fn) {
    auto r = std::make_unique<FnResult>();
    r->fn = std::move(fn);
    App::Get().Workers().PostResult(std::move(r));
}

void PostEnumJob(int frameId, uint32_t navGen, LPCITEMIDLIST folder, bool showHidden, bool fullNames) {
    auto j = std::make_unique<EnumJob>();
    j->frameId = frameId;
    j->navGen = navGen;
    j->folder = ClonePidl(folder);
    j->showHidden = showHidden;
    j->fullNames = fullNames;
    if (j->folder) App::Get().Workers().Post(std::move(j), true);
}

void PostIconJob(int frameId, const std::shared_ptr<std::atomic<uint32_t>>& token, uint32_t gen, uint32_t uid,
                 PidlPtr abs, int size, bool thumbnails, bool linkOverlay, bool checkBin) {
    auto j = std::make_unique<IconJob>();
    j->frameId = frameId;
    j->token = token;
    j->gen = gen;
    j->uid = uid;
    j->abs = std::move(abs);
    j->size = size;
    j->thumbs = thumbnails;
    j->link = linkOverlay;
    j->checkBin = checkBin;
    App::Get().Workers().Post(std::move(j), false);
}

void PostTitleIconJob(int frameId, uint32_t folderGen, LPCITEMIDLIST folder, int size) {
    auto j = std::make_unique<TitleIconJob>();
    j->frameId = frameId;
    j->folderGen = folderGen;
    j->folder = ClonePidl(folder);
    j->size = size;
    if (j->folder) App::Get().Workers().Post(std::move(j), true);
}

void PostInfoTipJob(int frameId, uint32_t folderGen, uint32_t uid, PidlPtr abs) {
    auto j = std::make_unique<InfoTipJob>();
    j->frameId = frameId;
    j->folderGen = folderGen;
    j->uid = uid;
    j->abs = std::move(abs);
    App::Get().Workers().Post(std::move(j), true);
}
