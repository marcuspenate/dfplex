// Developer tool: walk DFHack's runtime type information for a struct and report
// every member that would make swapping that struct between players unsafe or
// semantically interesting (raw pointers, opaque blobs, non-vector containers,
// unions, embedded polymorphic objects).

#include "typescan.h"

#include "DataDefs.h"
#include "DataIdentity.h"
#include "VTableInterpose.h"

#include <cstring>
#include <fstream>
#include <map>

namespace dfplex {

using namespace DFHack;

namespace {

struct Scanner {
    std::ostream &os;
    std::map<std::string, int> counts;

    void note(const std::string &kind, const std::string &path, const std::string &detail) {
        counts[kind]++;
        os << kind << "\t" << path << "\t" << detail << "\n";
    }

    void scan_type(const type_identity *t, const std::string &path) {
        if (!t)
            return;
        // Containers first: several identity_type values (CONTAINER, PTR_CONTAINER,
        // STL_PTR_VECTOR, BIT_CONTAINER, BUFFER) are all container_identity subclasses.
        if (t->isContainer()) {
            auto c = static_cast<const container_identity *>(t);
            std::string name = t->getFullName();
            bool vec = name.find("vector") != std::string::npos;
            auto ty = t->type();
            if (ty == IDTYPE_STL_PTR_VECTOR || ty == IDTYPE_PTR_CONTAINER) {
                note(ty == IDTYPE_STL_PTR_VECTOR ? "VECTOR_PTR" : "PTR_CONTAINER", path, name);
                return; // don't follow pointees
            }
            if (!vec && ty != IDTYPE_BUFFER)
                note("CONTAINER", path, name);
            scan_type(c->getItemType(), path + "[]");
            return;
        }
        switch (t->type()) {
        case IDTYPE_STRUCT:
        case IDTYPE_CLASS:
        case IDTYPE_UNION:
        case IDTYPE_GLOBAL:
            break;
        case IDTYPE_OPAQUE:
            note("OPAQUE", path, t->getFullName());
            return;
        default:
            return;
        }

        if (t->type() == IDTYPE_UNION)
            note("UNION", path, t->getFullName());
        if (t->type() == IDTYPE_CLASS && !path.empty())
            note("EMBEDDED_CLASS", path, t->getFullName());

        auto st = static_cast<const struct_identity *>(t);
        std::vector<const struct_identity *> chain;
        for (auto p = st; p; p = p->getParent())
            chain.insert(chain.begin(), p);
        for (auto s : chain) {
            for (auto f = s->getFields(); f && f->mode != struct_field_info::END; ++f) {
                std::string fp = path.empty() ? std::string(f->name ? f->name : "?")
                                              : path + "." + (f->name ? f->name : "?");
                scan_field(f, fp);
            }
        }
    }

    void scan_field(const struct_field_info *f, const std::string &path) {
        switch (f->mode) {
        case struct_field_info::PRIMITIVE:
        case struct_field_info::STATIC_STRING:
            if (f->type && f->type->type() == IDTYPE_OPAQUE)
                note("OPAQUE", path, f->type->getFullName());
            return;
        case struct_field_info::POINTER:
            note("POINTER", path, f->type ? f->type->getFullName() : std::string("void"));
            return;
        case struct_field_info::STATIC_ARRAY:
            scan_type(f->type, path + "[" + std::to_string(f->count) + "]");
            return;
        case struct_field_info::SUBSTRUCT:
            scan_type(f->type, path);
            return;
        case struct_field_info::CONTAINER:
            scan_type(f->type, path);
            return;
        case struct_field_info::STL_VECTOR_PTR:
            // here f->type is the pointee type, not a container identity
            note("VECTOR_PTR", path, f->type ? f->type->getFullName() + "*" : std::string("void*"));
            return;
        default:
            return;
        }
    }
};

} // namespace

bool scan_type_to_file(const std::string &type_name, const std::string &file, std::string &summary) {
    auto t = compound_identity::getTopScope();
    const type_identity *found = nullptr;
    for (auto ty : t)
        if (ty->getName() == type_name)
            found = ty;
    if (!found) {
        summary = "unknown top-level type: " + type_name;
        return false;
    }
    std::ofstream out(file);
    if (!out) {
        summary = "cannot write " + file;
        return false;
    }
    Scanner s{out};
    s.scan_type(found, "");
    summary.clear();
    for (auto &[k, n] : s.counts)
        summary += k + "=" + std::to_string(n) + " ";
    return true;
}

// ---------------------------------------------------------------------------------------
// Field-by-field diff of two instances of the same struct type.

namespace {

struct Differ {
    std::ostream &os;
    int ndiff = 0;

    void diff(const std::string &path, const std::string &what, const std::string &a, const std::string &b) {
        ++ndiff;
        os << path << "\t" << what << "\t" << a << "\t" << b << "\n";
    }

    static std::string int_str(const void *p, size_t n) {
        switch (n) {
        case 1: return std::to_string(*(const int8_t *)p);
        case 2: return std::to_string(*(const int16_t *)p);
        case 4: return std::to_string(*(const int32_t *)p);
        case 8: return std::to_string(*(const int64_t *)p);
        default: return "<" + std::to_string(n) + " bytes>";
        }
    }

    void value(const type_identity *t, const uint8_t *a, const uint8_t *b, const std::string &path) {
        if (!t)
            return;
        if (t->isContainer()) {
            // Only std::vector sizes are compared (libstdc++ layout: begin, end, capacity).
            auto c = static_cast<const container_identity *>(t);
            auto ty = t->type();
            if (ty == IDTYPE_BIT_CONTAINER || ty == IDTYPE_BUFFER ||
                t->getFullName().find("vector") == std::string::npos)
                return;
            auto item = c->getItemType();
            size_t es = item ? item->byte_size() : sizeof(void *);
            if (!es)
                return;
            auto va = (const uint8_t *const *)a, vb = (const uint8_t *const *)b;
            size_t na = (va[1] - va[0]) / es, nb = (vb[1] - vb[0]) / es;
            if (na != nb)
                diff(path, "size", std::to_string(na), std::to_string(nb));
            return;
        }
        switch (t->type()) {
        case IDTYPE_STRUCT:
        case IDTYPE_CLASS:
        case IDTYPE_GLOBAL:
            fields(static_cast<const struct_identity *>(t), a, b, path);
            return;
        case IDTYPE_PRIMITIVE: {
            std::string name = t->getFullName();
            if (name == "string") {
                auto &sa = *(const std::string *)a, &sb = *(const std::string *)b;
                if (sa != sb)
                    diff(path, "string", sa, sb);
            } else if (name != "path" && name != "char*" && memcmp(a, b, t->byte_size()) != 0) {
                diff(path, name, int_str(a, t->byte_size()), int_str(b, t->byte_size()));
            }
            return;
        }
        case IDTYPE_ENUM:
        case IDTYPE_BITFIELD:
            if (memcmp(a, b, t->byte_size()) != 0)
                diff(path, t->getFullName(), int_str(a, t->byte_size()), int_str(b, t->byte_size()));
            return;
        default: // pointers handled by caller, opaque/union skipped
            return;
        }
    }

    void fields(const struct_identity *st, const uint8_t *a, const uint8_t *b, const std::string &path) {
        std::vector<const struct_identity *> chain;
        for (auto p = st; p; p = p->getParent())
            chain.insert(chain.begin(), p);
        for (auto s : chain) {
            for (auto f = s->getFields(); f && f->mode != struct_field_info::END; ++f) {
                std::string fp = path.empty() ? std::string(f->name ? f->name : "?")
                                              : path + "." + (f->name ? f->name : "?");
                const uint8_t *fa = a + f->offset, *fb = b + f->offset;
                switch (f->mode) {
                case struct_field_info::PRIMITIVE:
                case struct_field_info::SUBSTRUCT:
                case struct_field_info::CONTAINER:
                    value(f->type, fa, fb, fp);
                    break;
                case struct_field_info::STATIC_STRING:
                    if (strncmp((const char *)fa, (const char *)fb, f->count) != 0)
                        diff(fp, "static-string", std::string((const char *)fa), std::string((const char *)fb));
                    break;
                case struct_field_info::POINTER: {
                    void *pa = *(void *const *)fa, *pb = *(void *const *)fb;
                    if ((pa == nullptr) != (pb == nullptr))
                        diff(fp, "pointer", pa ? "set" : "null", pb ? "set" : "null");
                    break;
                }
                case struct_field_info::STATIC_ARRAY:
                    if (f->type) {
                        size_t sz = f->type->byte_size();
                        for (size_t i = 0; i < f->count; ++i)
                            value(f->type, fa + i * sz, fb + i * sz, fp + "[" + std::to_string(i) + "]");
                    }
                    break;
                case struct_field_info::STL_VECTOR_PTR: {
                    auto &va = *(const std::vector<void *> *)fa, &vb = *(const std::vector<void *> *)fb;
                    if (va.size() != vb.size())
                        diff(fp, "size", std::to_string(va.size()), std::to_string(vb.size()));
                    break;
                }
                default:
                    break;
                }
            }
        }
    }
};

} // namespace

int diff_instances(const std::string &type_name, const void *a, const void *b, std::ostream &os) {
    const type_identity *found = nullptr;
    for (auto ty : compound_identity::getTopScope())
        if (ty->getName() == type_name)
            found = ty;
    if (!found || (found->type() != IDTYPE_STRUCT && found->type() != IDTYPE_CLASS))
        return -1;
    Differ d{os};
    d.fields(static_cast<const struct_identity *>(found), (const uint8_t *)a, (const uint8_t *)b, "");
    return d.ndiff;
}

} // namespace dfplex
