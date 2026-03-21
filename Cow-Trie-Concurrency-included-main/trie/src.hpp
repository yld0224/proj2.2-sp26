/*
 * Acknowledgement : Yuxuan Wang for Modifying the prototype of TrieStore class
 */

#ifndef SJTU_TRIE_HPP
#define SJTU_TRIE_HPP

#include <algorithm>
#include <cstddef>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sjtu {

class TrieNode {
   public:

    TrieNode() = default;

    explicit TrieNode(std::map<char, std::shared_ptr<const TrieNode>> children)
        : children_(std::move(children)) {}

    virtual ~TrieNode() = default;

    virtual auto Clone() const -> std::unique_ptr<TrieNode> {
        return std::make_unique<TrieNode>(children_);
    }

    std::map<char, std::shared_ptr<const TrieNode>> children_;

    bool is_value_node_{false};

};


template <class T>
class TrieNodeWithValue : public TrieNode {
   public:

    explicit TrieNodeWithValue(std::shared_ptr<T> value)
        : value_(std::move(value)) {
        this->is_value_node_ = true;
    }

    TrieNodeWithValue(std::map<char, std::shared_ptr<const TrieNode>> children,
                      std::shared_ptr<T> value)
        : TrieNode(std::move(children)), value_(std::move(value)) {
        this->is_value_node_ = true;
    }

    auto Clone() const -> std::unique_ptr<TrieNode> override {
        return std::make_unique<TrieNodeWithValue<T>>(children_, value_);
    }


    std::shared_ptr<T> value_;
};


class Trie {
   private:

    std::shared_ptr<const TrieNode> root_{nullptr};

    explicit Trie(std::shared_ptr<const TrieNode> root)
        : root_(std::move(root)) {}

   public:
    Trie() = default;

    template <class T>
    auto Get(std::string_view key) const -> const T*{
        std::shared_ptr<const TrieNode> cur = root_;
        if (!cur) {return nullptr;}
        auto iter = key.begin();
        while (true) {
            if (iter == key.end()){
                if (!cur -> is_value_node_){
                    return nullptr;
                } else {
                    auto ptr = std::dynamic_pointer_cast<const TrieNodeWithValue<T>>(cur);
                    if (!ptr) {return nullptr;}
                    return (*ptr).value_.get();
                }
            }
            auto subIt = (cur -> children_).find(*iter);
            if (subIt != (cur -> children_).end()){
                cur = subIt -> second;
                ++iter;
            } else {
                return nullptr;
            }
        }
    }

    template <class T>
    auto Put(std::string_view key, T value) const -> Trie{
        std::shared_ptr<TrieNode> new_root = root_ ? root_ -> Clone() : std::make_shared<TrieNode>(TrieNode());
        if (key.empty()) {
            auto valueNode = std::make_shared<TrieNodeWithValue<T>>(std::make_shared<T>(std::move(value)));
            valueNode -> children_ = new_root -> children_;
            return Trie(valueNode);
        }
        std::shared_ptr<TrieNode> cur = new_root;//边界情况分类讨论
        auto iter = key.begin();
        while (iter != key.end()) {
            char c = *iter;
            auto subIter = cur -> children_.find(c);
            std::shared_ptr<TrieNode> next_node;
            if (iter + 1 == key.end()) {
                auto value_node = std::make_shared<TrieNodeWithValue<T>>(std::make_shared<T>(std::move(value)));
                if (subIter != (cur -> children_).end()){
                    value_node -> children_ = subIter -> second -> children_;
                }
                next_node = value_node;
            } else {
                if (subIter != cur -> children_.end()){
                    next_node = subIter -> second -> Clone();
                } else {
                    next_node = std::make_shared<TrieNode>();
                }
            }
            cur -> children_[c] = next_node;
            cur = next_node;
            ++iter;
        }
        return Trie(new_root);
    }//从上往下找,逻辑是遇到一个存在的节点就复制,不存在就新建,其他的节点全部被重用.

    // Remove the key from the trie. If the key does not exist, return the
    // original trie. Otherwise, returns the new trie.
    auto Remove(std::string_view key) const -> Trie{
        if (!root_ || key.empty()) {return *this;}
        std::shared_ptr<TrieNode> new_root = root_ -> Clone();
        std::shared_ptr<TrieNode> cur = new_root;
        auto iter = key.begin();
        while (iter != key.end()) {
            auto subIter = cur -> children_.find(*iter);
            if (subIter == cur -> children_.end()) {
                return *this;
            } else {
                if (iter + 1 == key.end()) {
                    cur -> children_.erase(subIter);
                    break;
                }
                std::shared_ptr<TrieNode> next_node = subIter -> second -> Clone();
                cur -> children_.at(*iter) = next_node;
                cur = next_node;
                ++iter;
            }
        }
        return Trie(new_root);
    }
};

// This class is used to guard the value returned by the trie. It holds a
// reference to the root so that the reference to the value will not be
// invalidated.
template <class T>
class ValueGuard {
   public:
    ValueGuard(Trie root, const T& value)
        : root_(std::move(root)), value_(value) {}
    auto operator*() const -> const T& { return value_; }

   private:
    Trie root_;
    const T& value_;
};

// This class is a thread-safe wrapper around the Trie class. It provides a
// simple interface for accessing the trie. It should allow concurrent reads and
// a single write operation at the same time.
class TrieStore {
   public:
    // This function returns a ValueGuard object that holds a reference to the
    // value in the trie of the given version (default: newest version). If the
    // key does not exist in the trie, it will return std::nullopt.
    template <class T>
    auto Get(std::string_view key, size_t version = -1)
        -> std::optional<ValueGuard<T>>;

    // This function will insert the key-value pair into the trie. If the key
    // already exists in the trie, it will overwrite the value return the
    // version number after operation Hint: new version should only be visible
    // after the operation is committed(completed)
    template <class T>
    size_t Put(std::string_view key, T value);

    // This function will remove the key-value pair from the trie.
    // return the version number after operation
    // if the key does not exist, version number should not be increased
    size_t Remove(std::string_view key);

    // This function return the newest version number
    size_t get_version();

   private:
    // This mutex sequences all writes operations and allows only one write
    // operation at a time. Concurrent modifications should have the effect of
    // applying them in some sequential order
    std::mutex write_lock_;
    std::shared_mutex snapshots_lock_;

    // Stores all historical versions of trie
    // version number ranges from [0, snapshots_.size())
    std::vector<Trie> snapshots_{1};
};

}  // namespace sjtu

#endif  // SJTU_TRIE_HPP