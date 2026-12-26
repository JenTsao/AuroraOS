#ifndef MSG_QUEUE_HPP
#define MSG_QUEUE_HPP

#include "semaphore.hpp"

// 裸机环境下的定长泛型有界消息队列（基于 IrqGuard + Semaphore 阻塞/非阻塞同步）
template <typename T, int Capacity> class MessageQueue {
private:
    T buffer_[Capacity];
    volatile int head_ = 0;
    volatile int tail_ = 0;

    Semaphore items_;
    Semaphore spaces_;

public:
    constexpr MessageQueue() : buffer_{}, items_(0), spaces_(Capacity) {}

    void init() {
        IrqGuard guard;
        head_ = 0;
        tail_ = 0;
        items_.init(0);
        spaces_.init(Capacity);
    }

    // 生产者调用：向队列发送消息（追加到队尾），成功返回 true，失败（如未启动且队列满/被杀）返回 false
    bool push(const T& item) {
        if (!spaces_.wait()) {
            return false; // 绝不覆写未读槽位或破坏信号量容量不变量
        }

        {
            IrqGuard guard;
            int current_tail = tail_;
            buffer_[current_tail] = item;
            tail_ = (current_tail + 1) % Capacity;
        }

        items_.signal(); // 通知消费者：有新消息
        return true;
    }

    // 带超时的生产者调用：超时返回 false，否则入队并返回 true
    bool push_timeout(const T& item, uint32_t timeout_ticks) {
        if (!spaces_.wait(timeout_ticks)) {
            return false;
        }

        {
            IrqGuard guard;
            int current_tail = tail_;
            buffer_[current_tail] = item;
            tail_ = (current_tail + 1) % Capacity;
        }

        items_.signal();
        return true;
    }

    // 消费者调用（带显式成功标志，区分空失败与合法零值元素）
    bool pop(T& out) {
        if (!items_.wait()) {
            return false;
        }

        {
            IrqGuard guard;
            int current_head = head_;
            out = buffer_[current_head];
            head_ = (current_head + 1) % Capacity;
        }

        spaces_.signal();
        return true;
    }

    // 兼容旧签名消费者调用
    T pop() {
        T item{};
        (void)pop(item);
        return item;
    }

    // 带超时的消费者调用：超时返回 false，否则写入 out 并返回 true
    bool pop_timeout(T& out, uint32_t timeout_ticks) {
        if (!items_.wait(timeout_ticks)) {
            return false;
        }

        {
            IrqGuard guard;
            int current_head = head_;
            out = buffer_[current_head];
            head_ = (current_head + 1) % Capacity;
        }

        spaces_.signal();
        return true;
    }

    // 非阻塞生产者：队列已满时立即返回 false；ISR 中必须传 in_isr=true 禁止直接调度
    bool try_push(const T& item, bool in_isr = false) {
        if (!spaces_.try_wait())
            return false; // 队列已满，不阻塞

        {
            IrqGuard guard;
            int current_tail = tail_;
            buffer_[current_tail] = item;
            tail_ = (current_tail + 1) % Capacity;
        }

        items_.signal(in_isr);
        return true;
    }

    // 非阻塞消费者；ISR 中必须传 in_isr=true 禁止直接调度
    bool try_pop(T& out, bool in_isr = false) {
        if (!items_.try_wait())
            return false; // 队列为空，不阻塞

        {
            IrqGuard guard;
            int current_head = head_;
            out = buffer_[current_head];
            head_ = (current_head + 1) % Capacity;
        }

        spaces_.signal(in_isr);
        return true;
    }
};

#endif
