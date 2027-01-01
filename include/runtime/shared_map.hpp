#pragma once
#include <cstddef>
#include <memory>
#include <unordered_map>
#include <utility>

template <typename K, typename V>
class SharedMap {
  public:
    using Map = std::unordered_map<K, V>;
    using const_iterator = typename Map::const_iterator;

    const_iterator begin() const { return data_->begin(); }
    const_iterator end() const { return data_->end(); }
    const_iterator find(const K &key) const { return data_->find(key); }
    size_t count(const K &key) const { return data_->count(key); }
    size_t size() const { return data_->size(); }
    bool empty() const { return data_->empty(); }

    Map &mutate() {
        if (data_.use_count() > 1) data_ = std::make_shared<Map>(*data_);
        return *data_;
    }
    void clear() {
        if (data_.use_count() > 1) data_ = std::make_shared<Map>();
        else data_->clear();
    }

    const Map &get() const { return *data_; }
    const void *storage() const { return data_.get(); }

  private:
    std::shared_ptr<Map> data_ = std::make_shared<Map>();
};
