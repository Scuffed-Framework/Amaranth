#pragma once
#include <Core/Patterns.hpp>
#include <LowLevel/FileSystem/File.hpp>

#include <string>

#include "Connection.hpp"

namespace SF::Engine::Networking
{
    struct EmailAddressInfo
    {
        std::string Name;
        std::string Address;
    };

    struct SMTPServerInfo
    {
        std::string Server = "smtp.gmail.com";
        port_t Port        = 465;
    };

    struct EmailData
    {
        SMTPServerInfo Server;

        EmailAddressInfo Sender;
        EmailAddressInfo Recipient;
        std::string Header;
        std::string Body;
        std::vector<File> AttachedFiles;

        std::string Password;
    };

    enum FontSize
    {
        Small,
        Medium,
        Large,
        Huge
    };

    class EmailSender
    {
    public:
        static void Send(EmailData email) {}
    };

    class EmailBuilder : public BuilderPattern<EmailBuilder, EmailData>
    {
    private:
        std::string m_PlainBody;
        std::string m_HtmlBody;

        static std::string FontSizeToCss(FontSize size)
        {
            switch (size)
            {
                case Small:
                    return "12px";
                case Medium:
                    return "16px";
                case Large:
                    return "20px";
                case Huge:
                    return "28px";
                default:
                    return "16px";
            }
        }

        static std::string EscapeHtml(const std::string &text)
        {
            std::string out;
            out.reserve(text.size());
            for (char c: text)
            {
                switch (c)
                {
                    case '&':
                        out += "&amp;";
                        break;
                    case '<':
                        out += "&lt;";
                        break;
                    case '>':
                        out += "&gt;";
                        break;
                    case '"':
                        out += "&quot;";
                        break;
                    case '\n':
                        out += "<br>";
                        break;
                    default:
                        out += c;
                        break;
                }
            }
            return out;
        }

    public:
        EmailBuilder &Server(const SMTPServerInfo &Address)
        {
            m_Product.Server = Address;
            return Self();
        }

        EmailBuilder &Recipient(const EmailAddressInfo &info)
        {
            m_Product.Recipient = info;
            return Self();
        }

        EmailBuilder &Sender(const EmailAddressInfo &info)
        {
            m_Product.Sender = info;
            return Self();
        }

        EmailBuilder &Subject(const std::string &subject)
        {
            m_Product.Header = subject;
            return Self();
        }

        EmailBuilder &Password(const std::string &password)
        {
            m_Product.Password = password;
            return Self();
        }

        EmailBuilder &AddText(FontSize size, const std::string &text)
        {
            m_PlainBody += text;
            m_HtmlBody += "<span style=\"font-size: " + FontSizeToCss(size) + ";\">" + EscapeHtml(text) + "</span>";
            return Self();
        }

        EmailData BuildRawMimePayload() const
        {
            std::string boundary = "----=_SFEngineBoundary_001";
            std::ostringstream mime;

            mime << "From: \"" << m_Product.Sender.Name << "\" <" << m_Product.Sender.Address << ">\r\n"
                 << "To: \"" << m_Product.Recipient.Name << "\" <" << m_Product.Recipient.Address << ">\r\n"
                 << "Subject: " << m_Product.Header << "\r\n"
                 << "MIME-Version: 1.0\r\n"
                 << "Content-Type: multipart/alternative; boundary=\"" << boundary
                 << "\"\r\n\r\n"
                 // 1. Plain-text fallback
                 << "--" << boundary << "\r\n"
                 << "Content-Type: text/plain; charset=\"UTF-8\"\r\n\r\n"
                 << m_PlainBody
                 << "\r\n\r\n"
                 // 2. HTML version with font sizes
                 << "--" << boundary << "\r\n"
                 << "Content-Type: text/html; charset=\"UTF-8\"\r\n\r\n"
                 << "<!DOCTYPE html><html><body style=\"font-family: Arial, sans-serif;\">" << m_HtmlBody
                 << "</body></html>\r\n\r\n"
                 << "--" << boundary << "--\r\n";

            EmailData data = m_Product;
            data.Body      = mime.str();
            return data;
        }

        EmailBuilder &Build() = delete;

        void Send() const { return EmailSender::Send(BuildRawMimePayload()); }
    };
} // namespace SF::Engine::Networking
