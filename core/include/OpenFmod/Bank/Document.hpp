#ifndef OPENFMOD_BANK_DOCUMENT_HPP
#define OPENFMOD_BANK_DOCUMENT_HPP
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace OpenFmod::Bank {
// A `.bank` or `.strings.bank` as an editable chunk tree. Everything it holds
// is written back as it was read, unknown chunks included, so an unedited
// document serialises to the very bytes it came from.
class Document {
public:
    struct Node {
        std::string Id;
        std::string Form; // Of a LIST; empty otherwise.
        std::string_view Data; // Payload of a leaf; empty for a LIST.
        std::vector<Node> Children;
        char Padding{};
        bool IsList() const { return Id == "LIST"; }
        Node* Find(std::string_view id, std::string_view form = {});
        const Node* Find(std::string_view id, std::string_view form = {}) const;
        Node& Require(std::string_view id, std::string_view form = {});
        const Node& Require(std::string_view id, std::string_view form = {}) const;
    };
    explicit Document(std::string bytes);
    // Recomputes chunk sizes and padding. When the embedded sound banks move,
    // they keep their alignment and SNDH gets their new offsets.
    std::string Serialize() const;
    std::string_view GetSource() const;
    std::uint32_t GetVersion() const;
    // The chunks inside the RIFF header.
    std::vector<Node>& GetChunks();
    const std::vector<Node>& GetChunks() const;
    Node& GetProject();
    const Node& GetProject() const;
    // Keeps bytes for as long as this document or a copy of it lives.
    std::string_view Store(std::string bytes);
    Node MakeLeaf(std::string id, std::string payload);
    static Node MakeList(std::string form, std::vector<Node> children = {});
    // Counted lists: LCNT follows the number of entries. A list without
    // entries has no LCNT, as in FMOD's own banks.
    void Insert(Node& list, std::size_t index, Node node);
    void Erase(Node& list, std::size_t index);
    void Recount(Node& list);
private:
    std::shared_ptr<const std::string> source;
    std::vector<std::shared_ptr<const std::string>> storage;
    std::vector<Node> chunks;
    // Payloads of the SND chunks and where in the source they stood.
    std::vector<std::pair<const char*, std::size_t>> sounds;
};
}
#endif
