// Access tokens. There are a few accounts, no passwords and little enforcement: a token says
// who a program runs as, because programs and services ask.
#pragma once
#include <initializer_list>
#include <memory>

#include "../object.hpp"

namespace pn {

enum class Account : u8 { User, System, LocalService, NetworkService };

struct Token : Object {
    Token() : Object(ObjType::Token) {}
    Account account = Account::User;
    bool impersonation = false;
    u8 level = 2;  // SECURITY_IMPERSONATION_LEVEL
    u64 enabled = 0;  // privileges, by their LUID
    bool limited = false;  // Administrators only counts where it is denied something, and most privileges are gone
    bool bare = false;     // of the privileges only SeChangeNotify is left
    u8 trust = 0;          // integrity: 0 the account's own (high, or system), 1 medium, 2 low, 3 untrusted
    u32 logon = 0;    // whose groups it has: a record of its logon, 0 for the account's usual ones
    u64 id = 0;
};

std::shared_ptr<Token> make_token(u64 state);
// The parts that travel to another process, as one number.
u64 token_state(Object* token);
u64 system_token_state();
u64 user_token_state();  // what the user's programs start with
std::shared_ptr<Token> process_token();  // the one this process runs with
void set_process_token(u64 state);
std::shared_ptr<Token> effective_token();  // the thread's, else the process's

// What a security descriptor allows a token. generic: what the generic rights to read, write, execute and
// everything mean for the type of the object.
u32 generic_rights(u32 mask, const u32* generic);
// The rights that opening a file or pipe with this mask gives.
u32 file_rights(u32 mask);
u32 allowed_access(u64 sd, const Token& who, const u32* generic);

u32 write_sid(u64 at, u8 authority, std::initializer_list<u32> subs);
u32 write_account_sid(u64 at, Account a);
u32 integrity(const Token& t);  // 0x3000 is high

}  // namespace pn
