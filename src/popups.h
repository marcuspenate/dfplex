#pragma once
// Each player's own DF pop-up announcements (the boxes in the middle of the screen with an
// "Okay" button: a fey mood, a caravan arriving, ...).
//
// DF keeps them in world.status.popups and shows the front one, from a text box it prepares
// for it (world.status.mega_text) and a portrait (mega_portrait_hfid); "Okay" deletes the
// front one and prepares the next. All of that is world state, so on its own every player
// would see one shared queue, and whoever clicks "Okay" first would close it for everyone.
//
// So each player's UI state holds their own queue (with its text box and portrait), live
// while their UI state is (uistate::exchange): DF's own code shows it and closes it. Pop-ups
// the game adds to the host's queue are copied into every player's, and a new player starts
// with copies of what is up.

#include <cstdint>
#include <vector>

namespace df { struct popup_message; struct markup_text_boxst; }

namespace dfplex::popups {

// A player's queue while their UI state is stashed. Owns its pop-ups and text box.
class Own {
public:
    Own() = default;
    Own(Own &&o) noexcept;
    Own &operator=(Own &&o) noexcept;
    Own(const Own &) = delete;
    Own &operator=(const Own &) = delete;
    ~Own();

    // Starts as copies of the live (host's) queue. Until then, the player shares the host's.
    void copy_live();
    bool active() const { return text != nullptr; }

private:
    friend void exchange(Own &);
    friend int share_new(const std::vector<Own *> &);
    void release();
    void prepare_front(); // the text box and portrait for list.front(), as DF prepares them

    std::vector<df::popup_message *> list;
    df::markup_text_boxst *text = nullptr; // DF's mega_text for list.front()
    int32_t portrait = -1;                 // DF's mega_portrait_hfid for list.front()
};

// Exchanges `o` with DF's live queue, text box and portrait.
void exchange(Own &o);

// Copies the pop-ups the game added to the live (host's) queue since the last call into each
// of `players`. Call once per frame with the host's state live. Returns how many were new.
int share_new(const std::vector<Own *> &players);

} // namespace dfplex::popups
