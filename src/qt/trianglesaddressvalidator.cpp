#include "trianglesaddressvalidator.h"

#include "ens_resolver.h"

/* Base58 characters are:
     "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"

  This is:
  - All numbers except for '0'
  - All upper-case letters except for 'I' and 'O'
  - All lower-case letters except for 'l'

  User friendly Base58 input can map
  - 'l' and 'I' to '1'
  - '0' and 'O' to 'o'
*/

TrianglesAddressValidator::TrianglesAddressValidator(QObject *parent) :
    QValidator(parent)
{
}

QValidator::State TrianglesAddressValidator::validate(QString &input, int &pos) const
{
    // Correction
    for(int idx=0; idx<input.size();)
    {
        bool removeChar = false;
        QChar ch = input.at(idx);
        // Corrections made are very conservative on purpose, to avoid
        // users unexpectedly getting away with typos that would normally
        // be detected, and thus sending to the wrong address.
        switch(ch.unicode())
        {
        // Qt categorizes these as "Other_Format" not "Separator_Space"
        case 0x200B: // ZERO WIDTH SPACE
        case 0xFEFF: // ZERO WIDTH NO-BREAK SPACE
            removeChar = true;
            break;
        default:
            break;
        }
        // Remove whitespace
        if(ch.isSpace())
            removeChar = true;
        // To next character
        if(removeChar)
            input.remove(idx, 1);
        else
            ++idx;
    }

    // Validation
    QValidator::State state = QValidator::Acceptable;

    // Allow .onion addresses (base32 lowercase + digits 2-7 + period)
    bool isOnion = input.endsWith(".onion");

    // Allow ENS names (for example alice.eth): the labels are ASCII
    // letters, digits and hyphens, separated by periods. The SAME
    // canonical rules the wallet's ENS resolver applies decide whether
    // the name is well formed - the GUI must not accept something the
    // daemon would then refuse.
    bool isEnsName = false;
    if (input.contains('.') && !isOnion) {
        const auto canonical = triens::CanonicalName(input.toStdString());
        isEnsName = canonical.has_value();
    }
    // A name that LOOKS like one but is not canonical is still
    // Intermediate, not Invalid: the operator may still be typing it.
    const bool looksLikeEnsName = input.contains('.') && !isOnion;

    for(int idx=0; idx<input.size(); ++idx)
    {
        int ch = input.at(idx).unicode();

        if (isOnion)
        {
            // V3 onion: base32 (a-z, 2-7) + ".onion" suffix
            if ((ch >= 'a' && ch <= 'z') || (ch >= '2' && ch <= '7') || ch == '.')
            {
                // Valid onion character
            }
            else
            {
                state = QValidator::Invalid;
            }
        }
        else if (looksLikeEnsName)
        {
            // An ENS name: ASCII letters, digits, hyphens and the label
            // separator. The CANONICAL check above is what actually
            // accepts it; this loop only rejects characters that could
            // never be part of a name.
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                (ch >= '0' && ch <= '9') || ch == '-' || ch == '.')
            {
                // Valid name character
            }
            else
            {
                state = QValidator::Invalid;
            }
        }
        else if(((ch >= '0' && ch<='9') ||
           (ch >= 'a' && ch<='z') ||
           (ch >= 'A' && ch<='Z')) &&
           ch != 'l' && ch != 'I' && ch != '0' && ch != 'O')
        {
            // Alphanumeric and not a 'forbidden' character
        }
        else
        {
            state = QValidator::Invalid;
        }
    }

    // Empty address is "intermediate" input
    if(input.isEmpty())
    {
        state = QValidator::Intermediate;
    }

    // A name that is not yet canonical is Intermediate: the operator may
    // still be typing it, and the daemon will do the final check.
    if (looksLikeEnsName && !isEnsName)
    {
        state = QValidator::Intermediate;
    }

    return state;
}
